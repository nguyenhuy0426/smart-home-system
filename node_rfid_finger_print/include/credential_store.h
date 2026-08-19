#ifndef CREDENTIAL_STORE_H
#define CREDENTIAL_STORE_H

#include "access_control_pipeline.h"
#include "access_credential_privacy.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define ACCESS_MAX_RFID_CREDENTIALS 32
#define ACCESS_MAX_FINGERPRINT_CREDENTIALS 32

typedef struct {
    bool ready;
    uint8_t hmac_key[ACCESS_HMAC_KEY_SIZE];
    char rfid_hashes[ACCESS_MAX_RFID_CREDENTIALS][ACCESS_HASH_STRING_SIZE];
    size_t rfid_count;
    char fingerprint_hashes[ACCESS_MAX_FINGERPRINT_CREDENTIALS][ACCESS_HASH_STRING_SIZE];
    size_t fingerprint_count;
} credential_store_t;

typedef enum {
    CREDENTIAL_STORE_NAMESPACE_ERROR = -1,
    CREDENTIAL_STORE_NAMESPACE_ABSENT = 0,
    CREDENTIAL_STORE_NAMESPACE_PRESENT = 1,
} credential_store_namespace_state_t;

credential_store_namespace_state_t credential_store_namespace_state(void);
bool credential_store_bootstrap(credential_store_t *store);
bool credential_store_load(credential_store_t *store);

/*
 * Adds the HMAC hash of an RFID UID to the persistent allowlist. Only the
 * hash is stored, never the raw UID. Idempotent: re-presenting an enrolled
 * card succeeds and sets *out_already_enrolled. Fails when the store is not
 * ready (no HMAC key), the allowlist is full, or NVS writes fail.
 */
bool credential_store_enroll_rfid(credential_store_t *store,
                                  const uint8_t *uid,
                                  size_t uid_len,
                                  char *out_hash,
                                  size_t out_hash_size,
                                  bool *out_already_enrolled);
bool credential_store_authorize_rfid(const credential_store_t *store,
                                     const uint8_t *uid,
                                     size_t uid_len,
                                     char *out_hash,
                                     size_t out_hash_size);
bool credential_store_authorize_fingerprint(const credential_store_t *store,
                                            uint16_t page_id,
                                            char *out_hash,
                                            size_t out_hash_size);

/*
 * Adds the HMAC-SHA256 hash of the two-byte big-endian page ID to the
 * persistent fingerprint allowlist; only the hash is stored. Idempotent:
 * an already-enrolled ID succeeds and sets *out_already_enrolled. The hash
 * entry is committed before the count so a power loss never yields a
 * half-authorized credential.
 */
bool credential_store_enroll_fingerprint(credential_store_t *store,
                                         uint16_t page_id,
                                         bool *out_already_enrolled);

/*
 * Removes the hash of the two-byte big-endian page ID from the fingerprint
 * allowlist. Idempotent: an absent ID succeeds (rollback calls this even when
 * the enrollment hash was never stored). The deleted hash is made
 * unreachable before the count decrement is committed.
 */
bool credential_store_delete_fingerprint(credential_store_t *store,
                                         uint16_t page_id);

/*
 * Removes the hash of an RFID UID from the allowlist. Idempotent: a UID that is
 * not enrolled succeeds without touching NVS. The entry is made unreachable
 * before the count decrement is committed, so a power loss can only ever leave
 * the credential denied, never re-authorized.
 */
bool credential_store_delete_rfid(credential_store_t *store,
                                  const uint8_t *uid,
                                  size_t uid_len,
                                  bool *out_was_enrolled);
bool credential_store_delete_rfid_by_index(credential_store_t *store, size_t index);
void credential_store_clear_memory(credential_store_t *store);

#endif
