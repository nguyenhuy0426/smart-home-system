#ifndef PIN_STORE_H
#define PIN_STORE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * Persistent PIN verifiers for the access node.
 *
 * No PIN is ever stored, logged, or transmitted. Each slot keeps an
 * independent 16-byte random salt and the 32-byte output of a bounded
 * PBKDF2-HMAC-SHA256 derivation built on mbedtls' HMAC primitives, compared in
 * constant time. There is no compiled-in and no factory default PIN: with no
 * verifier stored, every PIN entry is denied.
 *
 * Wrong entries are rate limited per slot. Five wrong door PINs lock door-PIN
 * entry for 60 seconds, doubling on each further group of failures up to 15
 * minutes; five wrong master PINs lock administrative entry for 5 minutes. The
 * failure count and the lockout generation are persisted, so a power cycle
 * restarts the current cooldown instead of clearing it.
 */

#define PIN_STORE_SALT_SIZE 16U
#define PIN_STORE_VERIFIER_SIZE 32U
#define PIN_STORE_MIN_DIGITS 6U
#define PIN_STORE_MAX_DIGITS 12U

typedef enum {
    PIN_SLOT_DOOR = 0,
    PIN_SLOT_MASTER,
    PIN_SLOT_VISITOR,
} pin_slot_t;

typedef enum {
    PIN_VERIFY_OK = 0,
    PIN_VERIFY_REJECTED,
    PIN_VERIFY_LOCKED,
    PIN_VERIFY_ABSENT,
    PIN_VERIFY_ERROR,
} pin_verify_result_t;

typedef struct {
    bool ready;
    bool master_present;
    bool door_present;
    bool door_enabled;
    bool visitor_present;
    uint8_t door_failures;
    uint8_t master_failures;
    int64_t door_lock_remaining_ms;
    int64_t master_lock_remaining_ms;
} pin_store_status_t;

/* Opens the NVS namespace and loads verifier presence plus lockout state.
 * Returns false when NVS is unusable, in which case every verify call returns
 * PIN_VERIFY_ERROR and the node stays fail-closed on the keypad path. */
bool pin_store_init(void);

bool pin_store_is_ready(void);
bool pin_store_has_master(void);
bool pin_store_has_door(void);
bool pin_store_has_visitor(void);
bool pin_store_door_enabled(void);

/* Verifies a door PIN. The single-use visitor PIN is tried after the door PIN
 * and is erased on the first successful use; *out_visitor_used reports which
 * verifier matched so the caller can log it without disclosing the PIN. */
pin_verify_result_t pin_store_verify_door(const char *pin, size_t length,
                                          bool *out_visitor_used,
                                          int64_t now_ms);

pin_verify_result_t pin_store_verify_master(const char *pin, size_t length,
                                            int64_t now_ms);

/* Writes a new verifier with a fresh random salt. Committing a slot clears
 * that slot's failure counter. */
bool pin_store_set(pin_slot_t slot, const char *pin, size_t length);

/* Removes a verifier. Used by the visitor single-use path. */
bool pin_store_clear(pin_slot_t slot);

/* Toggles door-PIN authorization without touching the verifier (*007#). */
bool pin_store_set_door_enabled(bool enabled);

void pin_store_get_status(pin_store_status_t *out_status, int64_t now_ms);

#endif /* PIN_STORE_H */
