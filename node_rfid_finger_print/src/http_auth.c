#include "http_auth.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef ESP_PLATFORM
#include "psa/crypto.h"
#else
/* Host test build: same algorithm, OpenSSL-backed. */
#include <openssl/evp.h>
#include <openssl/hmac.h>
#endif

/* Accepted nonce shape: 8..32 chars of [A-Za-z0-9_-]. The upper bound is the
 * replay ring's storage width (HTTP_AUTH_NONCE_HEX_LEN): anything longer would
 * be truncated on record and the full strcmp replay check would never match,
 * silently disabling replay detection (audit finding 1). The gateway emits
 * exactly 32 lowercase hex, so reject longer nonces as malformed -- fail
 * closed rather than accept an unverifiable contract. */
static bool valid_nonce(const char *nonce)
{
    size_t length = strlen(nonce);
    if (length < 8U || length > HTTP_AUTH_NONCE_HEX_LEN) return false;
    for (size_t i = 0; i < length; i++) {
        char c = nonce[i];
        bool alnum = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                     (c >= '0' && c <= '9');
        if (!alnum && c != '_' && c != '-') return false;
    }
    return true;
}

static bool valid_hex(const char *value, size_t length)
{
    for (size_t i = 0; i < length; i++) {
        char c = value[i];
        bool digit = (c >= '0' && c <= '9');
        bool lower = (c >= 'a' && c <= 'f');
        bool upper = (c >= 'A' && c <= 'F');
        if (!digit && !lower && !upper) return false;
    }
    return value[length] == '\0';
}

/* Parses a decimal-ASCII epoch timestamp; rejects signs, junk and overflow. */
static bool parse_timestamp(const char *text, long long *out)
{
    if (text[0] == '\0' || text[0] == '-' || text[0] == '+') return false;
    size_t length = strlen(text);
    if (length > 19U) return false;
    for (size_t i = 0; i < length; i++) {
        if (text[i] < '0' || text[i] > '9') return false;
    }
    char *end = NULL;
    long long value = strtoll(text, &end, 10);
    if (end == NULL || *end != '\0' || value < 0) return false;
    *out = value;
    return true;
}

/* Constant-time comparison of two fixed-length hex strings (case-blind). */
static bool hex_equal(const char *a, const char *b)
{
    unsigned char difference = 0;
    for (size_t i = 0; i < HTTP_AUTH_SIGNATURE_HEX_LEN; i++) {
        unsigned char x = (unsigned char)a[i];
        unsigned char y = (unsigned char)b[i];
        if (x >= 'A' && x <= 'F') x = (unsigned char)(x - 'A' + 'a');
        if (y >= 'A' && y <= 'F') y = (unsigned char)(y - 'A' + 'a');
        difference |= (unsigned char)(x ^ y);
    }
    return difference == 0U;
}

static void to_lower_hex(const unsigned char *input, size_t length, char *output)
{
    static const char digits[] = "0123456789abcdef";
    for (size_t i = 0; i < length; i++) {
        output[2 * i] = digits[input[i] >> 4];
        output[2 * i + 1] = digits[input[i] & 0x0F];
    }
    output[2 * length] = '\0';
}

static bool hmac_sha256_hex(const char *key, const char *timestamp,
                            const char *nonce, const uint8_t *body,
                            size_t body_len,
                            char out_hex[HTTP_AUTH_SIGNATURE_HEX_LEN + 1])
{
    /* "<timestamp>\n<nonce>\n": timestamp is at most 19 digits. */
    char prefix[20U + HTTP_AUTH_NONCE_HEX_LEN + 2U];
    int prefix_len = snprintf(prefix, sizeof(prefix), "%s\n%s\n", timestamp, nonce);
    if (prefix_len <= 0 || (size_t)prefix_len >= sizeof(prefix)) return false;

    /* A NULL body pointer with zero length is accepted by both backends, but
     * keep the call explicit so no backend sees an unexpected NULL. */
    static const uint8_t empty = 0U;
    const uint8_t *body_ptr = (body != NULL) ? body : &empty;
    (void)body_ptr; /* used inside the platform-specific block below */

    unsigned char digest[32];
    size_t digest_len = 0U;

#ifdef ESP_PLATFORM
    psa_key_attributes_t attributes = PSA_KEY_ATTRIBUTES_INIT;
    psa_key_id_t key_id = 0;
    psa_set_key_type(&attributes, PSA_KEY_TYPE_HMAC);
    psa_set_key_bits(&attributes, strlen(key) * 8);
    psa_set_key_usage_flags(&attributes, PSA_KEY_USAGE_SIGN_MESSAGE);
    psa_set_key_algorithm(&attributes, PSA_ALG_HMAC(PSA_ALG_SHA_256));

    psa_status_t status = psa_crypto_init();
    if (status == PSA_SUCCESS) {
        status = psa_import_key(&attributes, (const uint8_t *)key,
                                strlen(key), &key_id);
    }
    psa_mac_operation_t op = psa_mac_operation_init();
    if (status == PSA_SUCCESS) {
        status = psa_mac_sign_setup(&op, key_id, PSA_ALG_HMAC(PSA_ALG_SHA_256));
    }
    if (status == PSA_SUCCESS) {
        status = psa_mac_update(&op, (const uint8_t *)prefix, (size_t)prefix_len);
    }
    if (status == PSA_SUCCESS) {
        status = psa_mac_update(&op, body_ptr, body_len);
    }
    if (status == PSA_SUCCESS) {
        status = psa_mac_sign_finish(&op, digest, sizeof(digest), &digest_len);
    }
    psa_mac_abort(&op);
    if (key_id != 0) (void)psa_destroy_key(key_id);
    psa_reset_key_attributes(&attributes);
    if (status != PSA_SUCCESS || digest_len != sizeof(digest)) return false;
#else
    /* Host test build: one-shot HMAC needs a single buffer, so concatenate
     * prefix and body. Test bodies are tiny and the stack budget here is not
     * constrained the way the ESP32 task stacks are. */
    unsigned char stream[sizeof(prefix) + 256];
    if ((size_t)prefix_len + body_len > sizeof(stream)) return false;
    memcpy(stream, prefix, (size_t)prefix_len);
    if (body_len > 0U && body != NULL) {
        memcpy(stream + prefix_len, body, body_len);
    }
    unsigned int openssl_len = 0U;
    HMAC(EVP_sha256(), key, (int)strlen(key),
         stream, (size_t)prefix_len + body_len, digest, &openssl_len);
    if (openssl_len != sizeof(digest)) return false;
    digest_len = openssl_len;
#endif

    to_lower_hex(digest, digest_len, out_hex);
    return true;
}

void http_auth_replay_init(http_auth_replay_t *replay)
{
    if (replay == NULL) return;
    memset(replay, 0, sizeof(*replay));
}

/* Returns false when the nonce is already recorded and not yet expired.
 *
 * Slot selection prefers genuinely free/expired slots over evicting occupied
 * ones. The previous version tracked a single "oldest" index across both
 * kinds, so once an early slot was claimed as free, a later free slot was
 * skipped and an occupied slot got evicted while free capacity existed
 * (audit finding 2). free_index and oldest_occupied_index are now tracked
 * separately; the strcmp replay check still runs for every occupied slot. */
static bool record_nonce(http_auth_replay_t *replay, const char *nonce,
                         int64_t expires_at_sec, int64_t now_sec)
{
    if (replay == NULL) return false;

    int free_index = -1;
    int oldest_occupied_index = -1;
    int64_t oldest_expiry = 0;
    for (size_t i = 0; i < HTTP_AUTH_REPLAY_ENTRIES; i++) {
        if (replay->expires_at_sec[i] == 0 ||
                replay->expires_at_sec[i] < now_sec) {
            replay->expires_at_sec[i] = 0; /* expired or empty slot */
            if (free_index < 0) free_index = (int)i;
            continue;
        }
        if (strcmp(replay->nonce[i], nonce) == 0) return false;
        if (oldest_occupied_index < 0 ||
                replay->expires_at_sec[i] < oldest_expiry) {
            oldest_occupied_index = (int)i;
            oldest_expiry = replay->expires_at_sec[i];
        }
    }
    /* Free/expired capacity first; only a completely full, unexpired ring
     * evicts the oldest occupied entry. */
    int target_index = (free_index >= 0) ? free_index : oldest_occupied_index;
    if (target_index < 0) return false; /* unreachable: ring is finite */

    replay->expires_at_sec[target_index] = expires_at_sec;
    snprintf(replay->nonce[target_index], HTTP_AUTH_NONCE_HEX_LEN + 1, "%s",
             nonce);
    return true;
}

http_auth_result_t http_auth_verify(http_auth_replay_t *replay,
                                    const char *auth_key,
                                    const char *timestamp,
                                    const char *nonce,
                                    const char *signature,
                                    const uint8_t *body, size_t body_len,
                                    int64_t now_sec)
{
    if (replay == NULL) return HTTP_AUTH_NOT_CONFIGURED;
    if (auth_key == NULL || strlen(auth_key) < HTTP_AUTH_MIN_KEY_LENGTH) {
        return HTTP_AUTH_NOT_CONFIGURED;
    }
    if (timestamp == NULL || nonce == NULL || signature == NULL) {
        return HTTP_AUTH_MISSING_HEADER;
    }

    long long request_time = 0;
    if (!parse_timestamp(timestamp, &request_time)) {
        return HTTP_AUTH_MALFORMED_HEADER;
    }
    if (!valid_nonce(nonce)) {
        return HTTP_AUTH_MALFORMED_HEADER;
    }
    if (!valid_hex(signature, HTTP_AUTH_SIGNATURE_HEX_LEN)) {
        return HTTP_AUTH_MALFORMED_HEADER;
    }
    if (request_time < now_sec - HTTP_AUTH_MAX_SKEW_SECONDS ||
            request_time > now_sec + HTTP_AUTH_MAX_SKEW_SECONDS) {
        return HTTP_AUTH_STALE_TIMESTAMP;
    }

    /* The signature covers the exact header strings, not re-serialised ones. */
    char expected[HTTP_AUTH_SIGNATURE_HEX_LEN + 1];
    if (!hmac_sha256_hex(auth_key, timestamp, nonce, body, body_len, expected)) {
        return HTTP_AUTH_NOT_CONFIGURED;
    }
    if (!hex_equal(expected, signature)) {
        return HTTP_AUTH_BAD_SIGNATURE;
    }

    /* Record the nonce only after the signature checks out. */
    if (!record_nonce(replay, nonce, request_time + HTTP_AUTH_MAX_SKEW_SECONDS,
                      now_sec)) {
        return HTTP_AUTH_REPLAYED_NONCE;
    }
    return HTTP_AUTH_OK;
}
