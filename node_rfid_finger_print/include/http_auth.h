#ifndef HTTP_AUTH_H
#define HTTP_AUTH_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * HMAC-SHA256 + timestamp + nonce authentication for the node's local HTTP
 * API (port 80). The gateway signs every request with the shared auth_key --
 * the value the node stores in NVS as `auth_key` and the gateway holds as
 * `ingest_hmac_secret` -- and the node verifies:
 *
 *   X-Auth-Timestamp: Unix epoch seconds, decimal ASCII
 *   X-Auth-Nonce:     8..32 chars of [A-Za-z0-9_-] (the gateway emits
 *                     32 lowercase hex); longer nonces are rejected as
 *                     MALFORMED_HEADER because the replay ring cannot
 *                     store more than 32 chars -- fail closed (audit)
 *   X-Auth-Signature: lowercase hex HMAC-SHA256 over
 *                     "<timestamp>\n<nonce>\n" + raw request body,
 *                     keyed with the ASCII bytes of auth_key
 *
 * This is the mirror image of ingest_auth.c, which authenticates the node's
 * telemetry toward the gateway (IngestAuthenticator.kt documents the exact
 * shared contract, including the +/- 300 s clock-skew window and the replay
 * rule). One secret, one scheme, the same window in both directions.
 *
 * Before signing, the gateway refused nothing: /api/control could open the
 * door relay and /api/credentials/delete could wipe the allowlist from any
 * device on the LAN. Every handler now runs http_auth_verify() first and
 * fails closed when the key is missing, the clock is unsynced, a header is
 * malformed, the timestamp is stale, the signature is bad, or the nonce has
 * been seen before inside the window.
 */

#define HTTP_AUTH_NONCE_HEX_LEN 32
#define HTTP_AUTH_SIGNATURE_HEX_LEN 64
#define HTTP_AUTH_MAX_SKEW_SECONDS 300L
#define HTTP_AUTH_MIN_KEY_LENGTH 32
#define HTTP_AUTH_REPLAY_ENTRIES 32

typedef enum {
    HTTP_AUTH_OK = 0,
    HTTP_AUTH_NOT_CONFIGURED,   /* auth key missing/too short: fail closed */
    HTTP_AUTH_MISSING_HEADER,   /* one of the three headers absent */
    HTTP_AUTH_MALFORMED_HEADER, /* timestamp/nonce/signature not in contract shape */
    HTTP_AUTH_STALE_TIMESTAMP,  /* outside +/- HTTP_AUTH_MAX_SKEW_SECONDS */
    HTTP_AUTH_BAD_SIGNATURE,    /* HMAC mismatch */
    HTTP_AUTH_REPLAYED_NONCE,   /* nonce already accepted inside the window */
} http_auth_result_t;

typedef struct {
    /* Ring of recently accepted nonces. expires_at_sec[i] == 0 is empty. */
    int64_t expires_at_sec[HTTP_AUTH_REPLAY_ENTRIES];
    char nonce[HTTP_AUTH_REPLAY_ENTRIES][HTTP_AUTH_NONCE_HEX_LEN + 1];
} http_auth_replay_t;

void http_auth_replay_init(http_auth_replay_t *replay);

/*
 * Verifies one request. replay records accepted nonces and must be the same
 * instance across calls for the node's HTTP server; body may be NULL when
 * body_len is 0 (GET requests sign an empty body). now_sec is the current
 * wall clock in epoch seconds; callers with an unsynced clock must fail
 * closed before calling. The nonce is recorded only after the signature
 * checks out, so unauthenticated traffic cannot poison the replay cache.
 */
http_auth_result_t http_auth_verify(http_auth_replay_t *replay,
                                    const char *auth_key,
                                    const char *timestamp,
                                    const char *nonce,
                                    const char *signature,
                                    const uint8_t *body, size_t body_len,
                                    int64_t now_sec);

#endif /* HTTP_AUTH_H */
