#ifndef FP_ID_ALLOC_H
#define FP_ID_ALLOC_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * Persistent allocation bitmap for TZM1026 fingerprint user IDs.
 *
 * Why this exists: the module's "get unused user id" command (0x0D) is
 * unverified on the connected revision, so the driver falls back to
 * user_count + 1. A deletion lowers the count without renumbering the
 * surviving IDs, so the next enrollment is handed an ID that is already
 * occupied. Enrolling onto an occupied ID does not raise the module user
 * count, the enrollment-verification criterion fails, and the rollback
 * deletes a template that belonged to someone else -- the reported
 * "recognized at first, later stops being recognized" failure. This
 * allocator is the ESP32-side source of truth: the set of IDs in use is a
 * bitmap that survives reboot, so an occupied ID can never be handed out
 * again regardless of what the module answers.
 *
 * IDs are 1..4095, matching TZM1026_MAX_USER_ID. 4096 bits = 512 bytes.
 */

#define FP_ID_ALLOC_MIN_ID 1u
#define FP_ID_ALLOC_MAX_ID 4095u
#define FP_ID_ALLOC_BITMAP_LEN 512u
/* One storage record: byte 0 = seeded flag, bytes 1..512 = bitmap. One
 * blob is one write, so the flag can never disagree with the bitmap. */
#define FP_ID_ALLOC_BLOB_LEN (1u + FP_ID_ALLOC_BITMAP_LEN)

typedef struct {
    uint8_t bitmap[FP_ID_ALLOC_BITMAP_LEN];
    bool seeded;   /* true once the bitmap has ever been persisted */
    bool ready;    /* false until init succeeded with storage */
    void *io_ctx;
    bool (*load)(void *ctx, uint8_t *blob, size_t len);
    bool (*store)(void *ctx, const uint8_t *blob, size_t len);
} fp_id_alloc_t;

typedef struct {
    void *ctx;
    bool (*load)(void *ctx, uint8_t *blob, size_t len);
    bool (*store)(void *ctx, const uint8_t *blob, size_t len);
} fp_id_alloc_io_t;

/*
 * Loads the persisted record; when no record exists yet the allocator
 * starts fresh (nothing used, seeded=false) and persists that state. A
 * storage failure on either side keeps ready=false and every later call
 * fails closed, because an unbacked allocation can duplicate IDs after a
 * reboot -- exactly the failure this module exists to prevent.
 */
bool fp_id_alloc_init(fp_id_alloc_t *alloc, const fp_id_alloc_io_t *io);

/*
 * One-time reconciliation with the module: if never seeded, marks IDs
 * 1..used_count as used and persists. A no-op once seeded. A storage
 * failure leaves seeded=false and returns false so the caller can abort
 * enrollment instead of building on an unpersisted bitmap.
 */
bool fp_id_alloc_seed_from_count(fp_id_alloc_t *alloc, uint16_t used_count);

/* Marks one ID used and persists. Idempotent for an already-used ID. */
bool fp_id_alloc_mark(fp_id_alloc_t *alloc, uint16_t id);

/*
 * Clears one ID and persists. Fails closed: if the store write fails the
 * bit stays SET (an ID we are unsure about is never handed out again) and
 * false is returned.
 */
bool fp_id_alloc_release(fp_id_alloc_t *alloc, uint16_t id);

/* Lowest free ID, or false when the space is exhausted / not ready. */
bool fp_id_alloc_next_free(const fp_id_alloc_t *alloc, uint16_t *out_id);

bool fp_id_alloc_is_used(const fp_id_alloc_t *alloc, uint16_t id);

#ifdef ESP_PLATFORM
#include "esp_err.h"

/*
 * Target-side wiring: initializes the static instance backed by NVS
 * (namespace "fp_ids", key "alloc", one FP_ID_ALLOC_BLOB_LEN blob).
 * Returns false on persistent storage failure; fp_id_alloc_default()
 * returns NULL until this succeeds.
 */
bool fp_id_alloc_init_nvs(void);
fp_id_alloc_t *fp_id_alloc_default(void);
#endif

#endif /* FP_ID_ALLOC_H */
