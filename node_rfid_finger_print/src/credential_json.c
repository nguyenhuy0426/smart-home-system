#include "credential_json.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

size_t credential_json_max_size(void)
{
    return (size_t)ACCESS_MAX_RFID_CREDENTIALS * 160U +
           (size_t)ACCESS_MAX_FINGERPRINT_CREDENTIALS * 128U + 128U;
}

/*
 * Appends one formatted fragment at *offset. Returns false (and pins *offset
 * to buf_size) as soon as the fragment cannot fit, so no subsequent call can
 * underflow buf_size - *offset into a huge unsigned size. The partial prefix
 * left in buf is NUL-terminated but must never be sent.
 */
static bool append(char *buf, size_t buf_size, size_t *offset,
                   const char *format, ...)
{
    if (*offset >= buf_size) return false;

    va_list args;
    va_start(args, format);
    int want = vsnprintf(buf + *offset, buf_size - *offset, format, args);
    va_end(args);

    if (want < 0) return false;
    if ((size_t)want < buf_size - *offset) {
        *offset += (size_t)want;
        return true;
    }
    *offset = buf_size;
    return false;
}

bool credential_json_build(char *buf, size_t buf_size,
                           const credential_store_t *store,
                           size_t *out_len)
{
    if (buf == NULL || buf_size == 0U || store == NULL || out_len == NULL) {
        return false;
    }

    size_t offset = 0U;
    if (!append(buf, buf_size, &offset,
                "{\"status\":\"ok\",\"rfid_count\":%u,\"fingerprint_count\":%u,"
                "\"rfid_credentials\":[",
                (unsigned)store->rfid_count, (unsigned)store->fingerprint_count)) {
        return false;
    }

    size_t rfid_used = store->rfid_count < ACCESS_MAX_RFID_CREDENTIALS
            ? store->rfid_count : ACCESS_MAX_RFID_CREDENTIALS;
    for (size_t i = 0; i < rfid_used; i++) {
        char hash_short[9];
        memcpy(hash_short, store->rfid_hashes[i], 8);
        hash_short[8] = '\0';
        if (!append(buf, buf_size, &offset,
                    "%s{\"index\":%u,\"type\":\"rfid\",\"label\":\"Thẻ RFID #%u\","
                    "\"hash\":\"%s...\",\"full_hash\":\"%s\"}",
                    i > 0U ? "," : "", (unsigned)i, (unsigned)(i + 1),
                    hash_short, store->rfid_hashes[i])) {
            return false;
        }
    }

    if (!append(buf, buf_size, &offset, "],\"fingerprint_credentials\":[")) {
        return false;
    }
    size_t fp_used = store->fingerprint_count < ACCESS_MAX_FINGERPRINT_CREDENTIALS
            ? store->fingerprint_count : ACCESS_MAX_FINGERPRINT_CREDENTIALS;
    for (size_t i = 0; i < fp_used; i++) {
        char hash_short[9];
        memcpy(hash_short, store->fingerprint_hashes[i], 8);
        hash_short[8] = '\0';
        if (!append(buf, buf_size, &offset,
                    "%s{\"index\":%u,\"type\":\"fingerprint\",\"id\":%u,"
                    "\"label\":\"Vân tay #%u\",\"hash\":\"%s...\"}",
                    i > 0U ? "," : "", (unsigned)i, (unsigned)(i + 1),
                    (unsigned)(i + 1), hash_short)) {
            return false;
        }
    }

    if (!append(buf, buf_size, &offset, "]}")) {
        return false;
    }
    *out_len = offset;
    return true;
}
