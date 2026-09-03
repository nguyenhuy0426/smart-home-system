/*
 * Guards http_auth.c: HMAC-SHA256 + timestamp + nonce verification for the
 * node's local HTTP API.
 *
 * The signer below re-implements the exact contract the gateway app uses
 * (IngestAuthenticator.kt's computeMac) with OpenSSL, so these tests prove
 * the firmware accepts precisely what the gateway produces and rejects
 * everything else: missing keys, malformed headers, stale timestamps, bad
 * signatures, tampered bodies, and replayed nonces.
 */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <openssl/evp.h>
#include <openssl/hmac.h>

#include "http_auth.h"

/* Test-only key. Deliberately NOT any value that ever shipped in the
 * product: the auth_key contract only requires >= 32 chars, so any
 * distinct 64-char ASCII string exercises the same code path. */
static const char k_key[] =
    "test-only-key-00000000000000000000000000000000000000000000000000";
static const char k_body[] = "{\"action\":\"UNLOCK\"}";

static void to_hex(const unsigned char *input, size_t length, char *output)
{
    static const char digits[] = "0123456789abcdef";
    for (size_t i = 0; i < length; i++) {
        output[2 * i] = digits[input[i] >> 4];
        output[2 * i + 1] = digits[input[i] & 0x0F];
    }
    output[2 * length] = '\0';
}

/* Signs exactly like the gateway app: "<ts>\n<nonce>\n" + raw body. */
static void sign(const char *timestamp, const char *nonce,
                 const uint8_t *body, size_t body_len,
                 char out_signature[HTTP_AUTH_SIGNATURE_HEX_LEN + 1])
{
    char prefix[64 + HTTP_AUTH_NONCE_HEX_LEN + 2];
    int prefix_len = snprintf(prefix, sizeof(prefix), "%s\n%s\n", timestamp, nonce);
    assert(prefix_len > 0 && (size_t)prefix_len < sizeof(prefix));

    /* The firmware feeds prefix and body into one HMAC stream; mirror that
     * with a single concatenated buffer. Test bodies are tiny. */
    uint8_t stream[sizeof(prefix) + 256];
    assert(prefix_len + (int)body_len <= (int)sizeof(stream));
    memcpy(stream, prefix, (size_t)prefix_len);
    if (body_len > 0U && body != NULL) {
        memcpy(stream + prefix_len, body, body_len);
    }

    unsigned char digest[32];
    unsigned int digest_len = 0;
    HMAC(EVP_sha256(), k_key, (int)strlen(k_key),
         stream, (size_t)prefix_len + body_len, digest, &digest_len);
    assert(digest_len == sizeof(digest));
    to_hex(digest, sizeof(digest), out_signature);
}

static http_auth_result_t verify(http_auth_replay_t *replay,
                                 const char *timestamp, const char *nonce,
                                 const char *signature,
                                 const uint8_t *body, size_t body_len,
                                 int64_t now_sec)
{
    return http_auth_verify(replay, k_key, timestamp, nonce, signature,
                            body, body_len, now_sec);
}

static void test_valid_post_is_accepted(void)
{
    http_auth_replay_t replay;
    http_auth_replay_init(&replay);
    const int64_t now = 1700000000LL;
    const char *ts = "1700000000";
    const char *nonce = "0123456789abcdef0123456789abcdef";
    char signature[HTTP_AUTH_SIGNATURE_HEX_LEN + 1];
    sign(ts, nonce, (const uint8_t *)k_body, strlen(k_body), signature);

    assert(verify(&replay, ts, nonce, signature,
                  (const uint8_t *)k_body, strlen(k_body), now) == HTTP_AUTH_OK);
}

static void test_valid_get_with_empty_body_is_accepted(void)
{
    http_auth_replay_t replay;
    http_auth_replay_init(&replay);
    const int64_t now = 1700000000LL;
    const char *ts = "1700000000";
    const char *nonce = "abcdefabcdefabcdefabcdefabcdefab";
    char signature[HTTP_AUTH_SIGNATURE_HEX_LEN + 1];
    sign(ts, nonce, NULL, 0, signature);

    assert(verify(&replay, ts, nonce, signature, NULL, 0, now) == HTTP_AUTH_OK);
}

static void test_short_key_fails_closed(void)
{
    http_auth_replay_t replay;
    http_auth_replay_init(&replay);
    const int64_t now = 1700000000LL;
    const char *ts = "1700000000";
    const char *nonce = "0123456789abcdef0123456789abcdef";
    char signature[HTTP_AUTH_SIGNATURE_HEX_LEN + 1];
    sign(ts, nonce, (const uint8_t *)k_body, strlen(k_body), signature);

    /* A 31-character key is below the contract floor: fail closed. */
    assert(http_auth_verify(&replay, "0123456789abcdef0123456789abcde",
                            ts, nonce, signature,
                            (const uint8_t *)k_body, strlen(k_body), now)
            == HTTP_AUTH_NOT_CONFIGURED);
}

static void test_missing_headers(void)
{
    http_auth_replay_t replay;
    http_auth_replay_init(&replay);
    const int64_t now = 1700000000LL;
    assert(verify(&replay, NULL, "nonce-abcdefgh", NULL, NULL, 0, now)
            == HTTP_AUTH_MISSING_HEADER);
    assert(verify(&replay, "1700000000", NULL, NULL, NULL, 0, now)
            == HTTP_AUTH_MISSING_HEADER);
    assert(verify(&replay, "1700000000", "nonce-abcdefgh", NULL, NULL, 0, now)
            == HTTP_AUTH_MISSING_HEADER);
}

static void test_malformed_headers(void)
{
    http_auth_replay_t replay;
    http_auth_replay_init(&replay);
    const int64_t now = 1700000000LL;
    const char *ts = "1700000000";
    const char *nonce = "0123456789abcdef0123456789abcdef";
    char signature[HTTP_AUTH_SIGNATURE_HEX_LEN + 1];
    sign(ts, nonce, (const uint8_t *)k_body, strlen(k_body), signature);

    assert(verify(&replay, "17x0000000", nonce, signature,
                  (const uint8_t *)k_body, strlen(k_body), now)
            == HTTP_AUTH_MALFORMED_HEADER);
    assert(verify(&replay, "-1700000000", nonce, signature,
                  (const uint8_t *)k_body, strlen(k_body), now)
            == HTTP_AUTH_MALFORMED_HEADER);
    assert(verify(&replay, "99999999999999999999999999999999", nonce, signature,
                  (const uint8_t *)k_body, strlen(k_body), now)
            == HTTP_AUTH_MALFORMED_HEADER);
    assert(verify(&replay, ts, "short", signature,
                  (const uint8_t *)k_body, strlen(k_body), now)
            == HTTP_AUTH_MALFORMED_HEADER);
    assert(verify(&replay, ts, "bad nonce!!bad nonce!!bad nonce!!", signature,
                  (const uint8_t *)k_body, strlen(k_body), now)
            == HTTP_AUTH_MALFORMED_HEADER);
    assert(verify(&replay, ts, nonce, "xyz", NULL, 0, now)
            == HTTP_AUTH_MALFORMED_HEADER);
}

static void test_stale_timestamp(void)
{
    http_auth_replay_t replay;
    http_auth_replay_init(&replay);
    const int64_t now = 1700000000LL;
    const char *nonce = "0123456789abcdef0123456789abcdef";

    /* Exactly at the window edges: accepted. Distinct nonces per request:
     * the replay cache would otherwise flag the second as a replay. */
    char signature[HTTP_AUTH_SIGNATURE_HEX_LEN + 1];
    char ts_old[21], ts_new[21];
    snprintf(ts_old, sizeof(ts_old), "%lld", (long long)(now - HTTP_AUTH_MAX_SKEW_SECONDS));
    snprintf(ts_new, sizeof(ts_new), "%lld", (long long)(now + HTTP_AUTH_MAX_SKEW_SECONDS));
    sign(ts_old, nonce, (const uint8_t *)k_body, strlen(k_body), signature);
    assert(verify(&replay, ts_old, nonce, signature,
                  (const uint8_t *)k_body, strlen(k_body), now) == HTTP_AUTH_OK);
    const char *nonce_new = "fedcbafedcbafedcbafedcbafedcbafe";
    sign(ts_new, nonce_new, (const uint8_t *)k_body, strlen(k_body), signature);
    assert(verify(&replay, ts_new, nonce_new, signature,
                  (const uint8_t *)k_body, strlen(k_body), now) == HTTP_AUTH_OK);

    /* One second past the edge: rejected. */
    char ts_past[21];
    snprintf(ts_past, sizeof(ts_past), "%lld",
             (long long)(now - HTTP_AUTH_MAX_SKEW_SECONDS - 1));
    sign(ts_past, nonce, (const uint8_t *)k_body, strlen(k_body), signature);
    assert(verify(&replay, ts_past, nonce, signature,
                  (const uint8_t *)k_body, strlen(k_body), now)
            == HTTP_AUTH_STALE_TIMESTAMP);
}

static void test_bad_signature_and_tampered_body(void)
{
    http_auth_replay_t replay;
    http_auth_replay_init(&replay);
    const int64_t now = 1700000000LL;
    const char *ts = "1700000000";
    const char *nonce = "0123456789abcdef0123456789abcdef";
    char signature[HTTP_AUTH_SIGNATURE_HEX_LEN + 1];
    sign(ts, nonce, (const uint8_t *)k_body, strlen(k_body), signature);

    signature[0] = signature[0] == 'a' ? 'b' : 'a';
    assert(verify(&replay, ts, nonce, signature,
                  (const uint8_t *)k_body, strlen(k_body), now)
            == HTTP_AUTH_BAD_SIGNATURE);

    /* Re-sign, then tamper with the body instead. */
    sign(ts, nonce, (const uint8_t *)k_body, strlen(k_body), signature);
    const char *tampered = "{\"action\":\"LOCK\"}";
    assert(verify(&replay, ts, nonce, signature,
                  (const uint8_t *)tampered, strlen(tampered), now)
            == HTTP_AUTH_BAD_SIGNATURE);
}

static void test_replayed_nonce_is_rejected(void)
{
    http_auth_replay_t replay;
    http_auth_replay_init(&replay);
    const int64_t now = 1700000000LL;
    const char *ts = "1700000000";
    const char *nonce = "0123456789abcdef0123456789abcdef";
    char signature[HTTP_AUTH_SIGNATURE_HEX_LEN + 1];
    sign(ts, nonce, (const uint8_t *)k_body, strlen(k_body), signature);

    assert(verify(&replay, ts, nonce, signature,
                  (const uint8_t *)k_body, strlen(k_body), now) == HTTP_AUTH_OK);
    /* Same nonce, same request: must be a replay. */
    assert(verify(&replay, ts, nonce, signature,
                  (const uint8_t *)k_body, strlen(k_body), now)
            == HTTP_AUTH_REPLAYED_NONCE);
}

static void test_unsigned_traffic_cannot_poison_the_replay_cache(void)
{
    http_auth_replay_t replay;
    http_auth_replay_init(&replay);
    const int64_t now = 1700000000LL;
    const char *ts = "1700000000";
    const char *nonce = "0123456789abcdef0123456789abcdef";
    char signature[HTTP_AUTH_SIGNATURE_HEX_LEN + 1];

    /* A garbage (but well-shaped) signature must fail BEFORE recording. */
    memset(signature, '0', HTTP_AUTH_SIGNATURE_HEX_LEN);
    signature[HTTP_AUTH_SIGNATURE_HEX_LEN] = '\0';
    assert(verify(&replay, ts, nonce, signature,
                  (const uint8_t *)k_body, strlen(k_body), now)
            == HTTP_AUTH_BAD_SIGNATURE);

    /* The legitimately signed request must still be accepted afterwards. */
    sign(ts, nonce, (const uint8_t *)k_body, strlen(k_body), signature);
    assert(verify(&replay, ts, nonce, signature,
                  (const uint8_t *)k_body, strlen(k_body), now) == HTTP_AUTH_OK);
}

static void test_ring_survives_a_full_window_of_requests(void)
{
    http_auth_replay_t replay;
    http_auth_replay_init(&replay);
    const int64_t now = 1700000000LL;
    char ts[21];
    snprintf(ts, sizeof(ts), "%lld", (long long)now);

    /* More distinct nonces than ring entries: none may be falsely flagged. */
    for (int i = 0; i < HTTP_AUTH_REPLAY_ENTRIES + 8; i++) {
        char nonce[HTTP_AUTH_NONCE_HEX_LEN + 1];
        snprintf(nonce, sizeof(nonce), "%032x", i);
        char signature[HTTP_AUTH_SIGNATURE_HEX_LEN + 1];
        sign(ts, nonce, (const uint8_t *)k_body, strlen(k_body), signature);
        assert(verify(&replay, ts, nonce, signature,
                      (const uint8_t *)k_body, strlen(k_body), now)
                == HTTP_AUTH_OK);
    }
}

static void test_uppercase_signature_is_accepted(void)
{
    http_auth_replay_t replay;
    http_auth_replay_init(&replay);
    const int64_t now = 1700000000LL;
    const char *ts = "1700000000";
    const char *nonce = "0123456789abcdef0123456789abcdef";
    char signature[HTTP_AUTH_SIGNATURE_HEX_LEN + 1];
    sign(ts, nonce, (const uint8_t *)k_body, strlen(k_body), signature);
    for (size_t i = 0; i < HTTP_AUTH_SIGNATURE_HEX_LEN; i++) {
        char c = signature[i];
        if (c >= 'a' && c <= 'f') signature[i] = (char)(c - 'a' + 'A');
    }

    assert(verify(&replay, ts, nonce, signature,
                  (const uint8_t *)k_body, strlen(k_body), now) == HTTP_AUTH_OK);
}

/* Audit finding 1: the replay ring stores HTTP_AUTH_NONCE_HEX_LEN + 1 bytes
 * per nonce, so a longer nonce used to be truncated on record and the full
 * strcmp replay check could never match -- replay detection silently disabled
 * for that request. The node must reject anything longer than 32 chars as a
 * malformed header and still accept the gateway's exact 32-char output. */
static void test_nonce_longer_than_replay_storage_is_rejected(void)
{
    http_auth_replay_t replay;
    http_auth_replay_init(&replay);
    const int64_t now = 1700000000LL;
    const char *ts = "1700000000";

    /* 33 valid-charset chars: one past the ring's storage width. */
    const char *too_long = "0123456789abcdef0123456789abcdefZ";
    assert(strlen(too_long) == HTTP_AUTH_NONCE_HEX_LEN + 1);
    char signature[HTTP_AUTH_SIGNATURE_HEX_LEN + 1];
    sign(ts, too_long, (const uint8_t *)k_body, strlen(k_body), signature);
    assert(verify(&replay, ts, too_long, signature,
                  (const uint8_t *)k_body, strlen(k_body), now)
            == HTTP_AUTH_MALFORMED_HEADER);

    /* Exactly 32 chars still verifies and records normally. */
    const char *exact = "0123456789abcdef0123456789abcdef";
    assert(strlen(exact) == HTTP_AUTH_NONCE_HEX_LEN);
    sign(ts, exact, (const uint8_t *)k_body, strlen(k_body), signature);
    assert(verify(&replay, ts, exact, signature,
                  (const uint8_t *)k_body, strlen(k_body), now) == HTTP_AUTH_OK);
    assert(verify(&replay, ts, exact, signature,
                  (const uint8_t *)k_body, strlen(k_body), now)
            == HTTP_AUTH_REPLAYED_NONCE);
}

/* Audit finding 2: record_nonce() must prefer free/expired slots over
 * evicting occupied ones. The replay struct is populated directly (it is a
 * plain struct in the header) so slot selection is exercised in isolation:
 * slot 0 expired, slots 1..3 occupied with far-future expiry. The next
 * accepted nonce lands in the free slot, and the live entry in slot 1 must
 * keep blocking its nonce as a replay instead of being evicted. */
static void test_record_prefers_free_slot_over_evicting_occupied(void)
{
    http_auth_replay_t replay;
    http_auth_replay_init(&replay);
    const int64_t now = 1700000000LL;
    const int64_t far_future = 4000000000LL; /* well past any skew window */

    /* Slot 0 expired; slots 1..3 occupied and alive with distinct nonces. */
    replay.nonce[1][0] = 'a'; /* "a...": padded by init's memset */
    replay.nonce[2][0] = 'b';
    replay.nonce[3][0] = 'c';
    for (int i = 1; i <= 3; i++) {
        snprintf(replay.nonce[i], sizeof(replay.nonce[i]), "%032x", i);
        replay.expires_at_sec[i] = far_future;
    }
    assert(replay.expires_at_sec[0] == 0);

    /* A legitimately signed request with a fresh nonce: must be accepted. */
    const char *ts = "1700000000";
    const char *fresh = "1234567890abcdef1234567890abcdef";
    char signature[HTTP_AUTH_SIGNATURE_HEX_LEN + 1];
    sign(ts, fresh, (const uint8_t *)k_body, strlen(k_body), signature);
    assert(verify(&replay, ts, fresh, signature,
                  (const uint8_t *)k_body, strlen(k_body), now) == HTTP_AUTH_OK);

    /* (a) The fresh nonce is now in the ring: replay. */
    assert(verify(&replay, ts, fresh, signature,
                  (const uint8_t *)k_body, strlen(k_body), now)
            == HTTP_AUTH_REPLAYED_NONCE);

    /* (b) Slot 1's nonce survived the record: still a replay, not evicted. */
    char signature_b[HTTP_AUTH_SIGNATURE_HEX_LEN + 1];
    sign(ts, replay.nonce[1], (const uint8_t *)k_body, strlen(k_body),
         signature_b);
    assert(verify(&replay, ts, replay.nonce[1], signature_b,
                  (const uint8_t *)k_body, strlen(k_body), now)
            == HTTP_AUTH_REPLAYED_NONCE);
}

int main(void)
{
    test_valid_post_is_accepted();
    test_valid_get_with_empty_body_is_accepted();
    test_short_key_fails_closed();
    test_missing_headers();
    test_malformed_headers();
    test_stale_timestamp();
    test_bad_signature_and_tampered_body();
    test_replayed_nonce_is_rejected();
    test_unsigned_traffic_cannot_poison_the_replay_cache();
    test_ring_survives_a_full_window_of_requests();
    test_uppercase_signature_is_accepted();
    test_nonce_longer_than_replay_storage_is_rejected();
    test_record_prefers_free_slot_over_evicting_occupied();
    printf("http_auth_tests: all passed\n");
    return 0;
}
