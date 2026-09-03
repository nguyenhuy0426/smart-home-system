#include "fp_diag_store.h"

#include "sdkconfig.h"

#if CONFIG_ACCESS_FP_DIAG_LOG

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "nvs.h"
#include "nvs_flash.h"

#include <string.h>

static const char *TAG = "FP_DIAG";

#define FP_DIAG_NAMESPACE "fp_diag"
#define FP_DIAG_KEY_BLOB "records"
#define FP_DIAG_KEY_BOOT "boot_id"

/* Yield to the console between chunks so a full dump cannot monopolise the
 * owning task long enough to matter to the watchdog. */
#define FP_DIAG_DUMP_YIELD_EVERY 8U

static fp_diag_log_t s_log;
/* Staging for the NVS blob. Load and flush are both driven by the single
 * owning task and never overlap, so one buffer serves both. */
static uint8_t s_blob[FP_DIAG_BLOB_SIZE];
static uint8_t s_attempt;
static bool s_nvs_available;
static bool s_persist_disabled;

static void on_transaction(void *ctx, const tzm1026_transaction_diag_t *diag);

static bool open_namespace(nvs_open_mode_t mode, nvs_handle_t *out_handle)
{
    if (s_persist_disabled) return false;
    esp_err_t error = nvs_open(FP_DIAG_NAMESPACE, mode, out_handle);
    if (error != ESP_OK) {
        ESP_LOGW(TAG, "nvs_open namespace=%s mode=%d result=%s",
                FP_DIAG_NAMESPACE, (int)mode, esp_err_to_name(error));
        return false;
    }
    return true;
}

static uint16_t next_boot_id(nvs_handle_t handle)
{
    uint16_t boot_id = 0;
    if (nvs_get_u16(handle, FP_DIAG_KEY_BOOT, &boot_id) != ESP_OK) boot_id = 0;
    boot_id++;
    esp_err_t error = nvs_set_u16(handle, FP_DIAG_KEY_BOOT, boot_id);
    if (error == ESP_OK) nvs_commit(handle);
    return boot_id;
}

static bool load_records(nvs_handle_t handle, uint16_t boot_id)
{
    size_t length = sizeof(s_blob);
    esp_err_t error = nvs_get_blob(handle, FP_DIAG_KEY_BLOB, s_blob, &length);
    if (error != ESP_OK || length != sizeof(s_blob) ||
            !fp_diag_log_deserialize(&s_log, s_blob, length)) {
        if (error != ESP_ERR_NVS_NOT_FOUND) {
            ESP_LOGW(TAG, "retained log rejected result=%s length=%u expected=%u reason=%s",
                    esp_err_to_name(error), (unsigned)length,
                    (unsigned)sizeof(s_blob),
                    error == ESP_OK ? "bad_header_or_version" : "read_failed");
        }
        fp_diag_log_init(&s_log, boot_id);
        return false;
    }
    /* Deserialize restores the retained records but not the generation we are
     * about to write under. */
    s_log.boot_id = boot_id;
    return true;
}

bool fp_diag_store_init(void)
{
    fp_diag_log_init(&s_log, 1U);
    s_attempt = 0;
    s_persist_disabled = false;
    s_nvs_available = false;

    nvs_handle_t handle;
    if (open_namespace(NVS_READWRITE, &handle)) {
        uint16_t boot_id = next_boot_id(handle);
        bool restored = load_records(handle, boot_id);
        nvs_close(handle);
        s_nvs_available = true;
        ESP_LOGI(TAG, "init boot_id=%u retained_records=%u capacity=%u persistence=nvs",
                (unsigned)boot_id, (unsigned)fp_diag_log_count(&s_log),
                (unsigned)FP_DIAG_CAPACITY);
        (void)restored;
    } else {
        ESP_LOGW(TAG, "init persistence=ram_only reason=nvs_unavailable");
    }

    tzm1026_set_diag_sink(on_transaction, NULL);
    return s_nvs_available;
}

void fp_diag_store_set_attempt(uint8_t attempt)
{
    s_attempt = attempt;
}

void fp_diag_store_note_scan_status(tzm1026_scan_status_t status)
{
    /* Drops the verdict when the scan returned without reaching the wire, so
     * an earlier transaction never inherits it. */
    (void)fp_diag_log_set_last_scan_status(&s_log, TZM1026_CMD_RECOGNIZE,
            (int8_t)status);
}

static void on_transaction(void *ctx, const tzm1026_transaction_diag_t *diag)
{
    (void)ctx;
    if (diag == NULL) return;

    fp_diag_record_t record;
    memset(&record, 0, sizeof(record));
    record.uptime_ms = (uint32_t)(esp_timer_get_time() / 1000);
    record.duration_ms = diag->duration_ms;
    record.command = diag->command;
    record.attempt = s_attempt;
    record.rx_status = diag->rx_status;
    record.q1 = diag->q1;
    record.q2 = diag->q2;
    record.q3 = diag->q3;
    /* Q1/Q2 carry the big-endian user ID on the ACKs that report one; on the
     * others this is simply the raw pair, which is what a hex dump wants. */
    record.user_id = (uint16_t)(((uint16_t)diag->q1 << 8) | diag->q2);
    record.touch_level = diag->touch_level < 0
            ? 0xFFU : (uint8_t)(diag->touch_level & 0xFF);
    record.raw_length = diag->raw_length > FP_DIAG_RAW_BYTES
            ? FP_DIAG_RAW_BYTES : diag->raw_length;
    memcpy(record.raw, diag->raw, record.raw_length);

    fp_diag_log_record(&s_log, &record);
}

bool fp_diag_store_flush(uint16_t min_dirty)
{
    uint16_t dirty = fp_diag_log_dirty(&s_log);
    if (dirty == 0U || dirty < min_dirty) return true;
    if (!s_nvs_available || s_persist_disabled) return false;

    if (!fp_diag_log_serialize(&s_log, s_blob, sizeof(s_blob))) return false;

    nvs_handle_t handle;
    if (!open_namespace(NVS_READWRITE, &handle)) return false;

    esp_err_t error = nvs_set_blob(handle, FP_DIAG_KEY_BLOB, s_blob,
            sizeof(s_blob));
    if (error == ESP_OK) error = nvs_commit(handle);
    nvs_close(handle);

    if (error != ESP_OK) {
        /* Diagnostics must never compete with credential or PIN storage for
         * flash. On any space failure, drop the blob and stop persisting for
         * the rest of this boot; the RAM ring keeps recording. */
        if (error == ESP_ERR_NVS_NOT_ENOUGH_SPACE ||
                error == ESP_ERR_NVS_PAGE_FULL) {
            s_persist_disabled = true;
            nvs_handle_t erase_handle;
            if (nvs_open(FP_DIAG_NAMESPACE, NVS_READWRITE, &erase_handle) ==
                    ESP_OK) {
                nvs_erase_key(erase_handle, FP_DIAG_KEY_BLOB);
                nvs_commit(erase_handle);
                nvs_close(erase_handle);
            }
            ESP_LOGE(TAG, "flush result=%s action=persistence_disabled_blob_erased dirty=%u",
                    esp_err_to_name(error), (unsigned)dirty);
        } else {
            ESP_LOGW(TAG, "flush result=%s dirty=%u", esp_err_to_name(error),
                    (unsigned)dirty);
        }
        return false;
    }

    fp_diag_log_mark_persisted(&s_log);
    ESP_LOGI(TAG, "flush result=OK saved_records=%u newly_added=%u",
            (unsigned)fp_diag_log_count(&s_log), (unsigned)dirty);
    return true;
}

void fp_diag_store_dump(void)
{
    size_t count = fp_diag_log_count(&s_log);
    ESP_LOGI(TAG, "==== FPDIAG DUMP begin records=%u capacity=%u boot_id=%u ====",
            (unsigned)count, (unsigned)FP_DIAG_CAPACITY,
            (unsigned)s_log.boot_id);
    for (size_t index = 0; index < count; index++) {
        const fp_diag_record_t *record = fp_diag_log_at(&s_log, index);
        char line[FP_DIAG_LINE_SIZE];
        if (record != NULL && fp_diag_log_format(record, line, sizeof(line))) {
            ESP_LOGI(TAG, "%s", line);
        }
        if (((index + 1U) % FP_DIAG_DUMP_YIELD_EVERY) == 0U) {
            vTaskDelay(pdMS_TO_TICKS(10));
        }
    }
    ESP_LOGI(TAG, "==== FPDIAG DUMP end ====");
}

size_t fp_diag_store_count(void)
{
    return fp_diag_log_count(&s_log);
}

#else /* !CONFIG_ACCESS_FP_DIAG_LOG */

/*
 * Compiled out entirely rather than guarded at every call site, so main.c
 * reads the same whether diagnostics are built in or not.
 */
bool fp_diag_store_init(void) { return false; }
void fp_diag_store_set_attempt(uint8_t attempt) { (void)attempt; }
void fp_diag_store_note_scan_status(tzm1026_scan_status_t status)
{
    (void)status;
}
bool fp_diag_store_flush(uint16_t min_dirty) { (void)min_dirty; return true; }
void fp_diag_store_dump(void) { }
size_t fp_diag_store_count(void) { return 0U; }

#endif /* CONFIG_ACCESS_FP_DIAG_LOG */
