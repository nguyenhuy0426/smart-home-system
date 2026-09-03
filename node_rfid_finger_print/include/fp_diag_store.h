#ifndef FP_DIAG_STORE_H
#define FP_DIAG_STORE_H

#include "fp_diag_log.h"
#include "tzm1026.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/*
 * ESP-side owner of the fingerprint diagnostic ring: NVS persistence plus the
 * serial dump. The ring itself lives in fp_diag_log.c and is pure.
 *
 * Persistence uses its own NVS namespace so a diagnostic write can never be
 * confused with, or compete for the same keys as, credential or PIN storage.
 * If flash ever refuses the blob, persistence disables itself for the rest of
 * the boot and the in-RAM ring keeps working -- diagnostics must never be able
 * to starve security storage.
 *
 * All entry points must be called from the single task that owns the
 * fingerprint driver. There is no internal locking.
 */

/*
 * Loads any retained records, starts a new boot generation, and installs the
 * driver's transaction sink. Returns false when NVS is unavailable; the ring
 * still records in RAM in that case.
 */
bool fp_diag_store_init(void);

/*
 * Tags subsequent transactions with the retry index inside the current finger
 * touch. 0 means "not part of a scan attempt".
 */
void fp_diag_store_set_attempt(uint8_t attempt);

/* Patches the decoded verdict onto the transaction that just completed. */
void fp_diag_store_note_scan_status(tzm1026_scan_status_t status);

/*
 * Writes the ring to NVS when at least `min_dirty` records are unsaved. Call
 * only between transactions. Returns true when nothing needed saving or the
 * save succeeded.
 */
bool fp_diag_store_flush(uint16_t min_dirty);

/* Renders every retained record to the log, oldest first. */
void fp_diag_store_dump(void);

/* Retained record count. Call only from the owning task. */
size_t fp_diag_store_count(void);

#endif /* FP_DIAG_STORE_H */
