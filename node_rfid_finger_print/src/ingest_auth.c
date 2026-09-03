#include "ingest_auth.h"

#include "esp_log.h"
#include "esp_random.h"
#include "esp_sntp.h"
#include "esp_timer.h"
#include "psa/crypto.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#define TAG "INGEST_AUTH"
/* 2024-01-01T00:00:00Z: any earlier wall clock means SNTP has not synced. */
#define MIN_VALID_EPOCH 1704067200LL
#define MIN_AUTH_KEY_LENGTH 32

static bool s_sntp_started = false;

void ingest_auth_time_sync_start(void)
{
    if (s_sntp_started) return;
    esp_sntp_setoperatingmode(ESP_SNTP_OPMODE_POLL);
    esp_sntp_setservername(0, "pool.ntp.org");
    esp_sntp_init();
    s_sntp_started = true;
    ESP_LOGI(TAG, "SNTP time synchronization started");
}

bool ingest_auth_time_is_valid(void)
{
    return (long long)time(NULL) >= MIN_VALID_EPOCH;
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

bool ingest_auth_sign(const char *auth_key,
                      const char *body,
                      size_t body_length,
                      ingest_auth_headers_t *out_headers)
{
    if (auth_key == NULL || body == NULL || out_headers == NULL ||
            strlen(auth_key) < MIN_AUTH_KEY_LENGTH) {
        return false;
    }
    memset(out_headers, 0, sizeof(*out_headers));

    /*
     * Fail closed on an unsynced clock instead of fabricating a timestamp.
     * The old fallback substituted MIN_VALID_EPOCH + uptime, i.e. a
     * 2024-01-01-ish value. The gateway (IngestAuthenticator.kt) only accepts
     * timestamps within +/- MAX_CLOCK_SKEW_SECONDS (300 s) of its own clock, so
     * every such request was signed, transmitted and then answered with a 403
     * STALE_TIMESTAMP -- burning the payload and leaving the operator to debug
     * a rejection whose real cause (no SNTP yet) was never reported. It also
     * quietly weakened the replay window that timestamp exists to enforce.
     * ingest_auth.h has always documented this as a false; the implementation
     * simply did not honour it.
     */
    long long now = (long long)time(NULL);
    if (now < MIN_VALID_EPOCH) {
        ESP_LOGW(TAG, "refusing to sign: wall clock not synced yet (SNTP pending)");
        return false;
    }
    int written = snprintf(out_headers->timestamp,
            sizeof(out_headers->timestamp), "%lld", now);
    if (written <= 0 || (size_t)written >= sizeof(out_headers->timestamp)) {
        return false;
    }

    unsigned char nonce_bytes[INGEST_AUTH_NONCE_HEX_LEN / 2];
    esp_fill_random(nonce_bytes, sizeof(nonce_bytes));
    to_lower_hex(nonce_bytes, sizeof(nonce_bytes), out_headers->nonce);

    char prefix[sizeof(out_headers->timestamp) + sizeof(out_headers->nonce) + 2];
    int prefix_length = snprintf(prefix, sizeof(prefix), "%s\n%s\n",
            out_headers->timestamp, out_headers->nonce);
    if (prefix_length <= 0 || (size_t)prefix_length >= sizeof(prefix)) {
        return false;
    }

    psa_key_attributes_t attributes = PSA_KEY_ATTRIBUTES_INIT;
    psa_key_id_t key_id = 0;
    size_t digest_len = 0;
    unsigned char digest[32];
    psa_set_key_type(&attributes, PSA_KEY_TYPE_HMAC);
    psa_set_key_bits(&attributes, strlen(auth_key) * 8);
    psa_set_key_usage_flags(&attributes, PSA_KEY_USAGE_SIGN_MESSAGE);
    psa_set_key_algorithm(&attributes, PSA_ALG_HMAC(PSA_ALG_SHA_256));

    psa_status_t status = psa_crypto_init();
    if (status == PSA_SUCCESS) {
        status = psa_import_key(&attributes, (const uint8_t *)auth_key, strlen(auth_key), &key_id);
    }
    psa_mac_operation_t op = psa_mac_operation_init();
    if (status == PSA_SUCCESS) {
        status = psa_mac_sign_setup(&op, key_id, PSA_ALG_HMAC(PSA_ALG_SHA_256));
    }
    if (status == PSA_SUCCESS) {
        status = psa_mac_update(&op, (const uint8_t *)prefix, (size_t)prefix_length);
    }
    if (status == PSA_SUCCESS) {
        status = psa_mac_update(&op, (const uint8_t *)body, body_length);
    }
    if (status == PSA_SUCCESS) {
        status = psa_mac_sign_finish(&op, digest, sizeof(digest), &digest_len);
    }
    psa_mac_abort(&op);
    if (key_id != 0) (void)psa_destroy_key(key_id);
    psa_reset_key_attributes(&attributes);

    if (status != PSA_SUCCESS || digest_len != sizeof(digest)) {
        return false;
    }
    to_lower_hex(digest, sizeof(digest), out_headers->signature);
    return true;
}
