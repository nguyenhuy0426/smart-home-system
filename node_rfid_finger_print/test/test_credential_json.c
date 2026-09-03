/*
 * Guards the /api/credentials JSON assembly against the heap overflow that
 * shipped in the original handler:
 *
 *     offset += snprintf(buf + offset, 2048 - offset, ...)
 *
 * Once offset reached 2048 the second argument underflowed to a huge unsigned
 * value and snprintf wrote past the 2048-byte heap buffer. A full store of 32
 * RFID + 32 fingerprint credentials renders to roughly 7.5 KB, so the
 * overflow happened in normal operation with a populated allowlist, not just
 * in theory. This suite runs under AddressSanitizer + UBSan; the old code
 * aborts on the first overrun, the clamped rewrite must not.
 */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "credential_json.h"

static void fill_store(credential_store_t *store)
{
    memset(store, 0, sizeof(*store));
    store->ready = true;
    store->rfid_count = ACCESS_MAX_RFID_CREDENTIALS;
    store->fingerprint_count = ACCESS_MAX_FINGERPRINT_CREDENTIALS;
    for (size_t i = 0; i < ACCESS_MAX_RFID_CREDENTIALS; i++) {
        /* 64-hex hash, the maximum ACCESS_HASH_STRING_SIZE can hold. */
        snprintf(store->rfid_hashes[i], ACCESS_HASH_STRING_SIZE,
                 "%064x", (unsigned)(i * 2654435761U));
    }
    for (size_t i = 0; i < ACCESS_MAX_FINGERPRINT_CREDENTIALS; i++) {
        snprintf(store->fingerprint_hashes[i], ACCESS_HASH_STRING_SIZE,
                 "%064x", (unsigned)(i * 40503U));
    }
}

static void test_full_store_fits_its_computed_bound(void)
{
    credential_store_t store;
    fill_store(&store);

    const size_t bound = credential_json_max_size();
    char *buf = (char *)malloc(bound);
    assert(buf != NULL);

    size_t length = 0;
    assert(credential_json_build(buf, bound, &store, &length));
    assert(length > 0 && length < bound);
    assert(buf[length] == '\0');

    /* Spot-check the contract the app parses. */
    assert(strstr(buf, "\"status\":\"ok\"") != NULL);
    assert(strstr(buf, "\"rfid_count\":32") != NULL);
    assert(strstr(buf, "\"fingerprint_count\":32") != NULL);
    assert(strstr(buf, "\"rfid_credentials\":[{\"index\":0") != NULL);
    assert(strstr(buf, "\"full_hash\":\"") != NULL);
    assert(strstr(buf, "\"id\":32") != NULL);
    assert(strstr(buf, "\"fingerprint_credentials\":[{\"index\":0") != NULL);
    assert(buf[length - 1] == '}'); /* document closes cleanly */

    /* Every entry must be present. Each entry body carries 4 commas, there
     * are 31 separators per array, 3 in the header, 1 joining the arrays. */
    int commas = 0;
    for (size_t i = 0; i < length; i++) {
        if (buf[i] == ',') commas++;
    }
    assert(commas == 4 * 32 + 4 * 32 + 3 + 1 + 31 + 31);

    free(buf);
}

static void test_empty_store_renders_empty_arrays(void)
{
    credential_store_t store;
    memset(&store, 0, sizeof(store));

    char buf[256];
    size_t length = 0;
    assert(credential_json_build(buf, sizeof(buf), &store, &length));
    assert(strstr(buf, "\"rfid_credentials\":[]") != NULL);
    assert(strstr(buf, "\"fingerprint_credentials\":[]") != NULL);
    assert(buf[length - 1] == '}');
}

static void test_undersized_buffer_fails_closed_without_overrunning(void)
{
    credential_store_t store;
    fill_store(&store);

    /* Far too small for even the header; the old code would have written
     * past this. ASan aborts the process on the first overrun. */
    char small[64];
    memset(small, 0x41, sizeof(small));
    size_t length = 999;
    assert(!credential_json_build(small, sizeof(small), &store, &length));
    assert(length == 999); /* out_len untouched on failure */
}

static void test_null_inputs_fail_closed(void)
{
    credential_store_t store;
    fill_store(&store);
    char buf[256];
    size_t length = 0;

    assert(!credential_json_build(NULL, sizeof(buf), &store, &length));
    assert(!credential_json_build(buf, 0, &store, &length));
    assert(!credential_json_build(buf, sizeof(buf), NULL, &length));
    assert(!credential_json_build(buf, sizeof(buf), &store, NULL));
}

int main(void)
{
    test_full_store_fits_its_computed_bound();
    test_empty_store_renders_empty_arrays();
    test_undersized_buffer_fails_closed_without_overrunning();
    test_null_inputs_fail_closed();
    printf("credential_json_tests: all passed\n");
    return 0;
}
