#ifndef CREDENTIAL_JSON_H
#define CREDENTIAL_JSON_H

#include "credential_store.h"

#include <stdbool.h>
#include <stddef.h>

/*
 * Serialises the credential allowlist as the /api/credentials response
 * document. Kept out of main.c so the JSON assembly is host-testable and so
 * the exact shape the app parses (index/type/label/hash/full_hash, id for
 * fingerprints) lives in one place.
 *
 * The previous implementation accumulated with
 *     offset += snprintf(buf + offset, SIZE - offset, ...)
 * where SIZE was the heap size. Once offset reached SIZE the second argument
 * underflowed to a huge unsigned value and snprintf wrote past the end of the
 * buffer. With a full store of 32 RFID + 32 fingerprint credentials the
 * document is roughly 7.5 KB, so the old 2048-byte buffer overflowed in
 * normal operation, not just in theory. Every append here is clamped: the
 * write is refused as soon as the buffer is full, and a truncated document is
 * reported as a hard failure instead of being sent.
 */

/* Upper bound on the document for the largest allowed store, including the
 * enclosing object and array delimiters. 160/128 bytes per entry leave
 * headroom over the rendered length; the HTTP handler sizes its heap buffer
 * from this so a full store must fit. */
size_t credential_json_max_size(void);

/*
 * Builds the JSON document into buf, writing at most buf_size bytes and never
 * past the end. Returns true and stores the document length (excluding the
 * NUL terminator) in *out_len on success; returns false when the document
 * does not fit, which callers must treat as a hard failure (reply 500) --
 * never as "send the truncated prefix".
 */
bool credential_json_build(char *buf, size_t buf_size,
                           const credential_store_t *store,
                           size_t *out_len);

#endif /* CREDENTIAL_JSON_H */
