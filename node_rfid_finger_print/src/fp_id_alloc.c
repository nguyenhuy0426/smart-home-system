#include "fp_id_alloc.h"

#include <string.h>

#ifdef ESP_PLATFORM
#include "esp_log.h"
#include "nvs.h"
#endif

#define FP_ID_ALLOC_FLAG_BYTE 0u
#define FP_ID_ALLOC_BITMAP_OFFSET 1u

static bool id_in_range(uint16_t id)
{
    return id >= FP_ID_ALLOC_MIN_ID && id <= FP_ID_ALLOC_MAX_ID;
}

/* Bit 0 of bitmap[0] is ID 1; bit 7 of bitmap[0] is ID 8, and so on. */
static void set_bit(uint8_t *bitmap, uint16_t id)
{
    uint16_t index = (uint16_t)(id / 8u);
    uint8_t mask = (uint8_t)(1u << (id % 8u));
    bitmap[index] |= mask;
}

static void clear_bit(uint8_t *bitmap, uint16_t id)
{
    uint16_t index = (uint16_t)(id / 8u);
    uint8_t mask = (uint8_t)(1u << (id % 8u));
    bitmap[index] = (uint8_t)(bitmap[index] & (uint8_t)~mask);
}

static bool bit_is_set(const uint8_t *bitmap, uint16_t id)
{
    uint16_t index = (uint16_t)(id / 8u);
    uint8_t mask = (uint8_t)(1u << (id % 8u));
    return (bitmap[index] & mask) != 0u;
}

static void pack_blob(const fp_id_alloc_t *alloc, uint8_t *blob)
{
    memset(blob, 0, FP_ID_ALLOC_BLOB_LEN);
    blob[FP_ID_ALLOC_FLAG_BYTE] = alloc->seeded ? 1u : 0u;
    memcpy(blob + FP_ID_ALLOC_BITMAP_OFFSET, alloc->bitmap,
            FP_ID_ALLOC_BITMAP_LEN);
}

static bool persist(const fp_id_alloc_t *alloc)
{
    uint8_t blob[FP_ID_ALLOC_BLOB_LEN];
    pack_blob(alloc, blob);
    return alloc->store(alloc->io_ctx, blob, sizeof(blob));
}

bool fp_id_alloc_init(fp_id_alloc_t *alloc, const fp_id_alloc_io_t *io)
{
    if (alloc == NULL || io == NULL || io->load == NULL || io->store == NULL) {
        return false;
    }
    memset(alloc, 0, sizeof(*alloc));
    alloc->io_ctx = io->ctx;
    alloc->load = io->load;
    alloc->store = io->store;

    uint8_t blob[FP_ID_ALLOC_BLOB_LEN];
    if (!alloc->load(alloc->io_ctx, blob, sizeof(blob))) {
        /* No record yet (or unreadable): start fresh and persist the empty
         * state so the very first allocation is already crash-consistent. */
        if (!persist(alloc)) return false;
        alloc->ready = true;
        return true;
    }
    alloc->seeded = blob[FP_ID_ALLOC_FLAG_BYTE] != 0u;
    memcpy(alloc->bitmap, blob + FP_ID_ALLOC_BITMAP_OFFSET,
            FP_ID_ALLOC_BITMAP_LEN);
    alloc->ready = true;
    return true;
}

bool fp_id_alloc_seed_from_count(fp_id_alloc_t *alloc, uint16_t used_count)
{
    if (alloc == NULL || !alloc->ready) return false;
    if (alloc->seeded) return true;

    uint16_t mark_count = used_count;
    if (mark_count > FP_ID_ALLOC_MAX_ID) mark_count = FP_ID_ALLOC_MAX_ID;
    /* The module reports a count, not a set; the only honest reconciliation
     * is to assume the lowest IDs are the used ones. With the fallback that
     * handed out count+1 sequentially this is exact until the first delete,
     * and afterwards it errs toward marking IDs used, which never hands out
     * a duplicate -- it only wastes slots. */
    for (uint16_t id = FP_ID_ALLOC_MIN_ID; id <= mark_count; id++) {
        set_bit(alloc->bitmap, id);
    }
    /* Flip the flag BEFORE persisting so the stored blob already says
     * "seeded": the blob is the source of truth on reload, and persisting
     * first with the flag down would make every boot reconcile again. */
    alloc->seeded = true;
    if (!persist(alloc)) {
        alloc->seeded = false;
        return false;
    }
    return true;
}

bool fp_id_alloc_mark(fp_id_alloc_t *alloc, uint16_t id)
{
    if (alloc == NULL || !alloc->ready || !id_in_range(id)) return false;
    if (bit_is_set(alloc->bitmap, id)) return true;
    set_bit(alloc->bitmap, id);
    if (!persist(alloc)) {
        /* Roll the in-memory bit back out so the caller's view matches the
         * persisted state; a claimed-but-unstored ID would vanish on
         * reboot and be handed out again. */
        clear_bit(alloc->bitmap, id);
        return false;
    }
    return true;
}

bool fp_id_alloc_release(fp_id_alloc_t *alloc, uint16_t id)
{
    if (alloc == NULL || !alloc->ready || !id_in_range(id)) return false;
    if (!bit_is_set(alloc->bitmap, id)) return true;
    /* Persist FIRST with the bit still set is impossible in this design
     * (the blob mirrors memory), so instead: clear in memory, attempt the
     * write, and on failure set the bit back -- the safe direction is an
     * ID lost to reclamation, never an ID silently reused. */
    clear_bit(alloc->bitmap, id);
    if (!persist(alloc)) {
        set_bit(alloc->bitmap, id);
        return false;
    }
    return true;
}

bool fp_id_alloc_next_free(const fp_id_alloc_t *alloc, uint16_t *out_id)
{
    if (alloc == NULL || !alloc->ready || out_id == NULL) return false;
    for (uint16_t id = FP_ID_ALLOC_MIN_ID; id <= FP_ID_ALLOC_MAX_ID; id++) {
        if (!bit_is_set(alloc->bitmap, id)) {
            *out_id = id;
            return true;
        }
    }
    return false;
}

bool fp_id_alloc_is_used(const fp_id_alloc_t *alloc, uint16_t id)
{
    if (alloc == NULL || !alloc->ready || !id_in_range(id)) return true;
    return bit_is_set(alloc->bitmap, id);
}

#ifdef ESP_PLATFORM

#define FP_ID_ALLOC_TAG "FP_ID_ALLOC"
#define FP_ID_ALLOC_NVS_NAMESPACE "fp_ids"
#define FP_ID_ALLOC_NVS_KEY "alloc"

static fp_id_alloc_t s_fp_id_alloc;
static bool s_fp_id_alloc_ready;

static bool nvs_load(void *ctx, uint8_t *blob, size_t len)
{
    (void)ctx;
    nvs_handle_t handle = 0;
    if (nvs_open(FP_ID_ALLOC_NVS_NAMESPACE, NVS_READONLY, &handle) != ESP_OK) {
        return false;
    }
    size_t length = len;
    bool ok = nvs_get_blob(handle, FP_ID_ALLOC_NVS_KEY, blob, &length) ==
              ESP_OK && length == len;
    nvs_close(handle);
    return ok;
}

static bool nvs_store(void *ctx, const uint8_t *blob, size_t len)
{
    (void)ctx;
    nvs_handle_t handle = 0;
    if (nvs_open(FP_ID_ALLOC_NVS_NAMESPACE, NVS_READWRITE, &handle) != ESP_OK) {
        return false;
    }
    bool ok = nvs_set_blob(handle, FP_ID_ALLOC_NVS_KEY, blob, len) == ESP_OK &&
              nvs_commit(handle) == ESP_OK;
    nvs_close(handle);
    return ok;
}

bool fp_id_alloc_init_nvs(void)
{
    if (s_fp_id_alloc_ready) return true;
    fp_id_alloc_io_t io = {
        .ctx = NULL,
        .load = nvs_load,
        .store = nvs_store,
    };
    s_fp_id_alloc_ready = fp_id_alloc_init(&s_fp_id_alloc, &io);
    if (!s_fp_id_alloc_ready) {
        ESP_LOGE(FP_ID_ALLOC_TAG, "allocator unavailable; fingerprint enrollment disabled");
    }
    return s_fp_id_alloc_ready;
}

fp_id_alloc_t *fp_id_alloc_default(void)
{
    return s_fp_id_alloc_ready ? &s_fp_id_alloc : NULL;
}

#endif /* ESP_PLATFORM */
