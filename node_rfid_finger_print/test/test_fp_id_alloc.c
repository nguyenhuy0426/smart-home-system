#include "fp_id_alloc.h"

#include <assert.h>
#include <stdio.h>
#include <string.h>

/*
 * RAM-backed fake storage. `fail_store_after` simulates a persistent write
 * failure: every store() call from then on returns false without saving.
 */

typedef struct {
    uint8_t blob[FP_ID_ALLOC_BLOB_LEN];
    bool present;
    int store_calls;
    int fail_store_after; /* -1 = never fail */
} fake_storage_t;

static fake_storage_t g_storage;

static bool fake_load(void *ctx, uint8_t *blob, size_t len)
{
    (void)ctx;
    assert(len == FP_ID_ALLOC_BLOB_LEN);
    if (!g_storage.present) return false;
    memcpy(blob, g_storage.blob, len);
    return true;
}

static bool fake_store(void *ctx, const uint8_t *blob, size_t len)
{
    (void)ctx;
    assert(len == FP_ID_ALLOC_BLOB_LEN);
    g_storage.store_calls++;
    if (g_storage.fail_store_after >= 0 &&
            g_storage.store_calls > g_storage.fail_store_after) {
        return false;
    }
    memcpy(g_storage.blob, blob, len);
    g_storage.present = true;
    return true;
}

static void storage_reset(void)
{
    memset(&g_storage, 0, sizeof(g_storage));
    g_storage.fail_store_after = -1;
}

static void make_allocator(fp_id_alloc_t *alloc)
{
    fp_id_alloc_io_t io = {
        .ctx = NULL,
        .load = fake_load,
        .store = fake_store,
    };
    assert(fp_id_alloc_init(alloc, &io));
    assert(alloc->ready);
}

static void test_init_fresh_starts_empty_and_persists(void)
{
    storage_reset();
    fp_id_alloc_t alloc;
    make_allocator(&alloc);
    assert(!alloc.seeded);
    /* The empty state was persisted on first init. */
    assert(g_storage.present);
    assert(g_storage.blob[0] == 0u);

    uint16_t id = 0;
    assert(fp_id_alloc_next_free(&alloc, &id));
    assert(id == FP_ID_ALLOC_MIN_ID);
    assert(!fp_id_alloc_is_used(&alloc, 1u));
}

static void test_init_loads_persisted_bitmap(void)
{
    storage_reset();
    fp_id_alloc_t alloc;
    make_allocator(&alloc);
    assert(fp_id_alloc_mark(&alloc, 5u));
    assert(fp_id_alloc_mark(&alloc, 4095u));
    uint16_t id = 0;
    assert(fp_id_alloc_next_free(&alloc, &id));
    assert(id == 1u);

    /* A second instance sees the same allocation state. */
    fp_id_alloc_t reloaded;
    make_allocator(&reloaded);
    /* mark() claims IDs but is not reconciliation: seeded stays false until
     * the module count confirms the bitmap, so a fresh install that was only
     * ever written by mark() re-seeds from the count on its next boot. */
    assert(!reloaded.seeded);
    assert(fp_id_alloc_is_used(&reloaded, 5u));
    assert(fp_id_alloc_is_used(&reloaded, 4095u));
    assert(!fp_id_alloc_is_used(&reloaded, 4u));
    assert(fp_id_alloc_seed_from_count(&reloaded, 2u));
    assert(reloaded.seeded);
}

static void test_mark_release_round_trip(void)
{
    storage_reset();
    fp_id_alloc_t alloc;
    make_allocator(&alloc);

    /* Mark is idempotent. */
    assert(fp_id_alloc_mark(&alloc, 7u));
    assert(fp_id_alloc_mark(&alloc, 7u));
    assert(fp_id_alloc_is_used(&alloc, 7u));

    uint16_t id = 0;
    assert(fp_id_alloc_next_free(&alloc, &id));
    assert(id == 1u);

    /* Release frees the slot for reuse. */
    assert(fp_id_alloc_release(&alloc, 7u));
    assert(!fp_id_alloc_is_used(&alloc, 7u));
    /* Releasing a free ID is a no-op success. */
    assert(fp_id_alloc_release(&alloc, 7u));
    assert(fp_id_alloc_next_free(&alloc, &id));
    assert(id == 1u);
}

static void test_release_storage_failure_keeps_bit_set(void)
{
    storage_reset();
    fp_id_alloc_t alloc;
    make_allocator(&alloc);
    assert(fp_id_alloc_mark(&alloc, 3u));
    int stores_so_far = g_storage.store_calls;

    /* Next write fails. */
    g_storage.fail_store_after = stores_so_far;
    assert(!fp_id_alloc_release(&alloc, 3u));
    /* Safe direction: the ID must stay allocated. */
    assert(fp_id_alloc_is_used(&alloc, 3u));

    g_storage.fail_store_after = -1;
    assert(fp_id_alloc_release(&alloc, 3u));
    assert(!fp_id_alloc_is_used(&alloc, 3u));
}

static void test_mark_storage_failure_does_not_claim(void)
{
    storage_reset();
    fp_id_alloc_t alloc;
    make_allocator(&alloc);
    int stores_so_far = g_storage.store_calls;
    g_storage.fail_store_after = stores_so_far;

    assert(!fp_id_alloc_mark(&alloc, 9u));
    /* The failed claim must not survive in memory either: a later instance
     * loading persisted state would hand the same ID out again. */
    assert(!fp_id_alloc_is_used(&alloc, 9u));

    g_storage.fail_store_after = -1;
    assert(fp_id_alloc_mark(&alloc, 9u));
    assert(fp_id_alloc_is_used(&alloc, 9u));
}

static void test_seed_from_count_marks_low_ids_once(void)
{
    storage_reset();
    fp_id_alloc_t alloc;
    make_allocator(&alloc);

    assert(fp_id_alloc_seed_from_count(&alloc, 3u));
    assert(alloc.seeded);
    assert(fp_id_alloc_is_used(&alloc, 1u));
    assert(fp_id_alloc_is_used(&alloc, 2u));
    assert(fp_id_alloc_is_used(&alloc, 3u));
    assert(!fp_id_alloc_is_used(&alloc, 4u));

    /* Seeding again is a no-op and does not mark more IDs. */
    assert(fp_id_alloc_seed_from_count(&alloc, 10u));
    assert(!fp_id_alloc_is_used(&alloc, 10u));

    /* The seeded flag and bitmap survive a reload. */
    fp_id_alloc_t reloaded;
    make_allocator(&reloaded);
    assert(reloaded.seeded);
    assert(fp_id_alloc_is_used(&reloaded, 3u));
    assert(!fp_id_alloc_is_used(&reloaded, 4u));
}

static void test_seed_persist_failure_stays_unseeded(void)
{
    storage_reset();
    fp_id_alloc_t alloc;
    make_allocator(&alloc);
    int stores_so_far = g_storage.store_calls;
    g_storage.fail_store_after = stores_so_far;

    assert(!fp_id_alloc_seed_from_count(&alloc, 3u));
    assert(!alloc.seeded);
    /* A retry once storage recovers must still work. */
    g_storage.fail_store_after = -1;
    assert(fp_id_alloc_seed_from_count(&alloc, 3u));
    assert(alloc.seeded);
}

static void test_next_free_scans_to_exhaustion(void)
{
    storage_reset();
    fp_id_alloc_t alloc;
    make_allocator(&alloc);

    for (uint16_t id = FP_ID_ALLOC_MIN_ID; id <= FP_ID_ALLOC_MAX_ID; id++) {
        assert(fp_id_alloc_mark(&alloc, id));
    }
    uint16_t id = 0;
    assert(!fp_id_alloc_next_free(&alloc, &id));
    /* After releasing one ID exactly that one is handed back. */
    assert(fp_id_alloc_release(&alloc, 2048u));
    assert(fp_id_alloc_next_free(&alloc, &id));
    assert(id == 2048u);
}

static void test_invalid_ids_fail_closed(void)
{
    storage_reset();
    fp_id_alloc_t alloc;
    make_allocator(&alloc);

    assert(!fp_id_alloc_mark(&alloc, 0u));
    assert(!fp_id_alloc_mark(&alloc, 4096u));
    assert(!fp_id_alloc_mark(&alloc, 65535u));
    assert(!fp_id_alloc_release(&alloc, 0u));
    assert(!fp_id_alloc_release(&alloc, 4096u));
    /* Is-used fails closed on nonsense IDs: never reports free. */
    assert(fp_id_alloc_is_used(&alloc, 0u));
    assert(fp_id_alloc_is_used(&alloc, 4096u));
    assert(!fp_id_alloc_next_free(&alloc, NULL));
    assert(!fp_id_alloc_mark(NULL, 1u));
}

int main(void)
{
    test_init_fresh_starts_empty_and_persists();
    test_init_loads_persisted_bitmap();
    test_mark_release_round_trip();
    test_release_storage_failure_keeps_bit_set();
    test_mark_storage_failure_does_not_claim();
    test_seed_from_count_marks_low_ids_once();
    test_seed_persist_failure_stays_unseeded();
    test_next_free_scans_to_exhaustion();
    test_invalid_ids_fail_closed();
    puts("fp_id_alloc_tests: all tests passed");
    return 0;
}
