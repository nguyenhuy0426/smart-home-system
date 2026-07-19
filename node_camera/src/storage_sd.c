#include "storage_sd.h"

#include "board_pins.h"
#include "camera_capture.h"
#include "frame_pipeline.h"
#include "runtime_coordinator.h"

#include "driver/sdmmc_host.h"
#include "esp_err.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_vfs_fat.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "sdmmc_cmd.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#define TAG "STORAGE_SD"
#define SD_MOUNT_POINT "/sdcard"
#define SD_CAMERA_DIRECTORY SD_MOUNT_POINT "/CAMERA"
#define SD_OWNERSHIP_MARKER SD_CAMERA_DIRECTORY "/OWNER.ID"
#define SD_OWNERSHIP_MAGIC "NODE_CAMERA_SD_V1\n"
#define SD_MOUNT_ATTEMPTS 3U
#define SD_MOUNT_BACKOFF_MS 500U
#define SD_MAX_REMOUNT_SEQUENCES 2U
#define SD_REMOUNT_BACKOFF_MS 30000ULL
#define SD_SINK_TIMEOUT_MS 5000U
#define SD_DIRECTORY_SCAN_LIMIT 65536U
#define SD_RETENTION_DELETE_LIMIT 8U
#define SD_PATH_BYTES 48U
#define SD_READBACK_BUFFER_BYTES 1024U
#define SD_MAX_FILE_SEQUENCE 0x0FFFFFFFU

typedef struct {
    sd_sink_policy_t policy;
    sdmmc_card_t *card;
    SemaphoreHandle_t mutex;
    storage_sd_stats_t stats;
    uint64_t last_attempt_ms;
    uint64_t next_remount_ms;
    uint32_t next_sequence;
    char latest_path[SD_PATH_BYTES];
    bool cleanup_exhausted;
    bool filesystem_corrupt;
    bool format_attempted_this_boot;
    bool format_recovery_active;
    uint32_t qualifying_failure_count;
} storage_sd_context_t;

static storage_sd_context_t s_sd;
static portMUX_TYPE s_stats_lock = portMUX_INITIALIZER_UNLOCKED;
static void set_ready(bool ready);
static uint32_t s_bounded_write_failure_logs;

static bool valid_jpeg(const uint8_t *jpeg, size_t length)
{
    return jpeg != NULL && length >= 4U && length <= CAMERA_MAX_JPEG_BYTES &&
            jpeg[0] == 0xffU && jpeg[1] == 0xd8U &&
            jpeg[length - 2U] == 0xffU && jpeg[length - 1U] == 0xd9U;
}

static void set_degraded(bool degraded)
{
    bool paused = false;
    if (degraded) {
        paused = frame_pipeline_set_sink_accepting(FRAME_SINK_SD, false, true);
    }
    portENTER_CRITICAL(&s_stats_lock);
    s_sd.stats.degraded = degraded;
    if (degraded && paused) s_sd.stats.intake_paused = true;
    portEXIT_CRITICAL(&s_stats_lock);
    if (degraded) set_ready(false);
}

static bool write_all_descriptor(int descriptor, const void *data, size_t length)
{
    const uint8_t *bytes = data;
    size_t offset = 0U;
    while (offset < length) {
        ssize_t written = write(descriptor, bytes + offset, length - offset);
        if (written <= 0) return false;
        offset += (size_t)written;
    }
    return true;
}

static bool verify_or_create_ownership_marker_locked(void)
{
    const char expected[] = SD_OWNERSHIP_MAGIC;
    int descriptor = open(SD_OWNERSHIP_MARKER, O_RDONLY);
    if (descriptor < 0 && errno == ENOENT) {
        descriptor = open(SD_OWNERSHIP_MARKER,
                O_WRONLY | O_CREAT | O_EXCL, 0600);
        if (descriptor >= 0) {
            bool written = write_all_descriptor(descriptor, expected,
                    sizeof(expected) - 1U) && fsync(descriptor) == 0;
            int close_result = close(descriptor);
            if (!written || close_result != 0) {
                (void)unlink(SD_OWNERSHIP_MARKER);
                descriptor = -1;
            } else {
                descriptor = open(SD_OWNERSHIP_MARKER, O_RDONLY);
            }
        }
    }

    char observed[sizeof(expected)] = {0};
    bool valid = descriptor >= 0 &&
            read(descriptor, observed, sizeof(expected) - 1U) ==
                    (ssize_t)(sizeof(expected) - 1U) &&
            read(descriptor, observed + sizeof(expected) - 1U, 1U) == 0 &&
            memcmp(observed, expected, sizeof(expected) - 1U) == 0;
    if (descriptor >= 0 && close(descriptor) != 0) valid = false;
    portENTER_CRITICAL(&s_stats_lock);
    s_sd.stats.ownership_marker_present = valid;
    portEXIT_CRITICAL(&s_stats_lock);
    if (!valid) {
        ESP_LOGE(TAG,
                 "Camera ownership marker is missing or invalid; recording may continue but automatic format is forbidden");
    }
    return valid;
}

static void record_storage_errno(int saved_errno)
{
    portENTER_CRITICAL(&s_stats_lock);
    s_sd.stats.last_errno = saved_errno;
    if (saved_errno == ENOSPC) {
        ++s_sd.stats.enospc_events;
        ++s_sd.qualifying_failure_count;
    }
    portEXIT_CRITICAL(&s_stats_lock);
}

static void log_write_failure_bounded(const char *stage, int saved_errno)
{
    if (s_bounded_write_failure_logs >= 8U) return;
    ++s_bounded_write_failure_logs;
    ESP_LOGE(TAG, "SD JPEG write failed stage=%s errno=%d occurrence=%u/8",
             stage, saved_errno, (unsigned)s_bounded_write_failure_logs);
}

static void set_ready(bool ready)
{
    portENTER_CRITICAL(&s_stats_lock);
    s_sd.stats.ready = ready;
    portEXIT_CRITICAL(&s_stats_lock);
    runtime_coordinator_set(RUNTIME_EVENT_STORAGE_READY, ready);
}

static bool parse_camera_filename(const char *name, uint32_t *sequence)
{
    if (name == NULL || sequence == NULL || strlen(name) != 12U ||
            (name[0] != 'C' && name[0] != 'c') ||
            strcasecmp(name + 8U, ".JPG") != 0) return false;
    uint32_t value = 0U;
    for (size_t index = 1U; index < 8U; ++index) {
        char character = name[index];
        uint32_t digit;
        if (character >= '0' && character <= '9') {
            digit = (uint32_t)(character - '0');
        } else if (character >= 'A' && character <= 'F') {
            digit = (uint32_t)(character - 'A' + 10);
        } else if (character >= 'a' && character <= 'f') {
            digit = (uint32_t)(character - 'a' + 10);
        } else {
            return false;
        }
        value = (value << 4U) | digit;
    }
    *sequence = value;
    return true;
}

static bool make_path(char *path, size_t capacity, char prefix,
                      uint32_t sequence, const char *extension)
{
    int length = snprintf(path, capacity, "%s/%c%07X.%s",
            SD_CAMERA_DIRECTORY, prefix, sequence & SD_MAX_FILE_SEQUENCE,
            extension);
    return length > 0 && (size_t)length < capacity;
}

static bool update_filesystem_space_locked(void)
{
    uint64_t total_bytes = 0U;
    uint64_t free_bytes = 0U;
    esp_err_t error = esp_vfs_fat_info(SD_MOUNT_POINT, &total_bytes,
                                       &free_bytes);
    if (error != ESP_OK) {
        int saved_errno = errno;
        portENTER_CRITICAL(&s_stats_lock);
        s_sd.stats.last_errno = saved_errno;
        ++s_sd.stats.removal_or_io_events;
        portEXIT_CRITICAL(&s_stats_lock);
        return false;
    }
    portENTER_CRITICAL(&s_stats_lock);
    s_sd.stats.filesystem_total_bytes = total_bytes;
    s_sd.stats.filesystem_free_bytes = free_bytes;
    portEXIT_CRITICAL(&s_stats_lock);
    return true;
}

static bool scan_directory_locked(void)
{
    if (mkdir(SD_CAMERA_DIRECTORY, 0750) != 0 && errno != EEXIST) {
        int saved_errno = errno;
        portENTER_CRITICAL(&s_stats_lock);
        ++s_sd.stats.directory_scan_failures;
        s_sd.stats.last_errno = saved_errno;
        portEXIT_CRITICAL(&s_stats_lock);
        ESP_LOGE(TAG, "Could not create %s errno=%d", SD_CAMERA_DIRECTORY,
                 saved_errno);
        return false;
    }
    (void)verify_or_create_ownership_marker_locked();
    DIR *directory = opendir(SD_CAMERA_DIRECTORY);
    if (directory == NULL) {
        int saved_errno = errno;
        portENTER_CRITICAL(&s_stats_lock);
        ++s_sd.stats.directory_scan_failures;
        s_sd.stats.last_errno = saved_errno;
        portEXIT_CRITICAL(&s_stats_lock);
        return false;
    }

    uint32_t count = 0U;
    uint64_t bytes = 0U;
    uint32_t maximum_sequence = 0U;
    bool have_sequence = false;
    bool bounded = true;
    struct dirent *entry;
    while ((entry = readdir(directory)) != NULL) {
        uint32_t sequence;
        if (!parse_camera_filename(entry->d_name, &sequence)) continue;
        if (count >= SD_DIRECTORY_SCAN_LIMIT) {
            bounded = false;
            break;
        }
        char path[SD_PATH_BYTES];
        if (!make_path(path, sizeof(path), 'C', sequence, "JPG")) continue;
        struct stat status;
        if (stat(path, &status) != 0 || !S_ISREG(status.st_mode) ||
                status.st_size < 0) continue;
        ++count;
        bytes += (uint64_t)status.st_size;
        if (!have_sequence || sequence > maximum_sequence) {
            maximum_sequence = sequence;
            have_sequence = true;
        }
    }
    int close_result = closedir(directory);
    portENTER_CRITICAL(&s_stats_lock);
    ++s_sd.stats.directory_scan_count;
    if (!bounded || close_result != 0) ++s_sd.stats.directory_scan_failures;
    s_sd.stats.tracked_file_count = count;
    s_sd.stats.tracked_file_bytes = bytes;
    portEXIT_CRITICAL(&s_stats_lock);
    if (!bounded || close_result != 0) {
        ESP_LOGE(TAG,
                 "SD camera directory exceeds bounded scan limit=%u or could not close; recording disabled",
                 SD_DIRECTORY_SCAN_LIMIT);
        return false;
    }
    s_sd.next_sequence = have_sequence ?
            ((maximum_sequence + 1U) & SD_MAX_FILE_SEQUENCE) : 0U;
    return update_filesystem_space_locked();
}

static void unmount_locked(void)
{
    if (s_sd.card != NULL) {
        esp_err_t error = esp_vfs_fat_sdcard_unmount(SD_MOUNT_POINT, s_sd.card);
        if (error != ESP_OK) {
            ESP_LOGE(TAG, "SD unmount failed: %s (0x%x)",
                     esp_err_to_name(error), (unsigned)error);
        }
        s_sd.card = NULL;
    }
    portENTER_CRITICAL(&s_stats_lock);
    s_sd.stats.mounted = false;
    portEXIT_CRITICAL(&s_stats_lock);
    set_ready(false);
}

static esp_err_t mount_once_locked(void)
{
    sdmmc_host_t host = SDMMC_HOST_DEFAULT();
    host.slot = BOARD_SDMMC_SLOT;
    host.max_freq_khz = 10000;
    sdmmc_slot_config_t slot = SDMMC_SLOT_CONFIG_DEFAULT();
    slot.width = 1;
    slot.flags |= SDMMC_SLOT_FLAG_INTERNAL_PULLUP;
    esp_vfs_fat_sdmmc_mount_config_t mount = {
        .format_if_mount_failed = false,
        .max_files = 4,
        .allocation_unit_size = 0,
        .disk_status_check_enable = true,
        .use_one_fat = false,
    };

    portENTER_CRITICAL(&s_stats_lock);
    ++s_sd.stats.mount_attempts;
    portEXIT_CRITICAL(&s_stats_lock);
    ESP_LOGI(TAG,
             "SD mount attempt: host_slot=%d width=1 CLK=%d CMD=%d D0=%d flash_led=%d four_bit_D1_conflict=%d format_if_failed=0 max_freq_khz=%d",
             BOARD_SDMMC_SLOT, BOARD_SDMMC_PIN_CLK, BOARD_SDMMC_PIN_CMD,
             BOARD_SDMMC_PIN_D0, BOARD_FLASH_LED_PIN,
             BOARD_SDMMC_PIN_D1 == BOARD_FLASH_LED_PIN, host.max_freq_khz);
    sdmmc_card_t *card = NULL;
    esp_err_t error = esp_vfs_fat_sdmmc_mount(SD_MOUNT_POINT, &host, &slot,
                                               &mount, &card);
    portENTER_CRITICAL(&s_stats_lock);
    s_sd.stats.last_mount_error = error;
    if (error == ESP_OK) ++s_sd.stats.mount_successes;
    else ++s_sd.stats.mount_failures;
    portEXIT_CRITICAL(&s_stats_lock);
    if (error != ESP_OK) {
        if (error == ESP_FAIL) {
            portENTER_CRITICAL(&s_stats_lock);
            s_sd.stats.permanent_mount_failure = true;
            portEXIT_CRITICAL(&s_stats_lock);
            ESP_LOGE(TAG,
                     "SD filesystem mount failed exactly: ESP_FAIL (0xffffffff); component FATFS result is logged above; format was not attempted and installed FF_FS_EXFAT=0");
        } else {
            ESP_LOGE(TAG, "SD card initialization failed exactly: %s (0x%x)",
                     esp_err_to_name(error), (unsigned)error);
        }
        return error;
    }

    s_sd.card = card;
    portENTER_CRITICAL(&s_stats_lock);
    s_sd.stats.mounted = true;
    s_sd.stats.permanent_mount_failure = false;
    s_sd.stats.card_capacity_bytes =
            (uint64_t)card->csd.capacity * card->csd.sector_size;
    portEXIT_CRITICAL(&s_stats_lock);
    if (!scan_directory_locked()) {
        unmount_locked();
        return ESP_FAIL;
    }
    set_ready(true);
    ESP_LOGI(TAG,
             "SD mounted without format: capacity=%llu filesystem_total=%llu free=%llu tracked_files=%u tracked_bytes=%llu retention_limit=%llu minimum_free=%llu ownership_marker=%d auto_format=%d",
             (unsigned long long)s_sd.stats.card_capacity_bytes,
             (unsigned long long)s_sd.stats.filesystem_total_bytes,
             (unsigned long long)s_sd.stats.filesystem_free_bytes,
             (unsigned)s_sd.stats.tracked_file_count,
             (unsigned long long)s_sd.stats.tracked_file_bytes,
             (unsigned long long)s_sd.stats.retention_limit_bytes,
             (unsigned long long)s_sd.policy.minimum_free_bytes,
             s_sd.stats.ownership_marker_present,
             s_sd.policy.auto_format_on_full);
    return ESP_OK;
}

static bool mount_bounded_locked(void)
{
    if (s_sd.stats.mounted) return true;
    uint32_t backoff_ms = SD_MOUNT_BACKOFF_MS;
    for (uint32_t attempt = 0U; attempt < SD_MOUNT_ATTEMPTS; ++attempt) {
        esp_err_t error = mount_once_locked();
        if (error == ESP_OK) return true;
        if (error == ESP_FAIL || s_sd.stats.permanent_mount_failure) return false;
        if (attempt + 1U < SD_MOUNT_ATTEMPTS) {
            portENTER_CRITICAL(&s_stats_lock);
            ++s_sd.stats.mount_retry_count;
            portEXIT_CRITICAL(&s_stats_lock);
            vTaskDelay(pdMS_TO_TICKS(backoff_ms));
            backoff_ms *= 2U;
        }
    }
    return false;
}

static bool find_oldest_locked(char *path, size_t capacity, uint64_t *bytes)
{
    DIR *directory = opendir(SD_CAMERA_DIRECTORY);
    if (directory == NULL) return false;
    uint32_t oldest = 0U;
    uint64_t oldest_bytes = 0U;
    bool found = false;
    uint32_t inspected = 0U;
    struct dirent *entry;
    while ((entry = readdir(directory)) != NULL) {
        uint32_t sequence;
        if (!parse_camera_filename(entry->d_name, &sequence)) continue;
        if (++inspected > SD_DIRECTORY_SCAN_LIMIT) {
            found = false;
            break;
        }
        char candidate[SD_PATH_BYTES];
        if (!make_path(candidate, sizeof(candidate), 'C', sequence, "JPG"))
            continue;
        struct stat status;
        if (stat(candidate, &status) != 0 || !S_ISREG(status.st_mode) ||
                status.st_size < 0) continue;
        if (!found || sequence < oldest) {
            oldest = sequence;
            oldest_bytes = (uint64_t)status.st_size;
            found = true;
        }
    }
    (void)closedir(directory);
    if (!found || !make_path(path, capacity, 'C', oldest, "JPG")) return false;
    *bytes = oldest_bytes;
    return true;
}

static bool enforce_retention_locked(size_t incoming)
{
    if ((uint64_t)incoming > s_sd.policy.maximum_storage_bytes) {
        portENTER_CRITICAL(&s_stats_lock);
        ++s_sd.stats.retention_rejections;
        portEXIT_CRITICAL(&s_stats_lock);
        return false;
    }
    if (!update_filesystem_space_locked()) return false;
    bool low_space = s_sd.stats.filesystem_free_bytes <
            s_sd.policy.minimum_free_bytes + (uint64_t)incoming;
    bool over_retention = s_sd.stats.tracked_file_bytes + incoming >
            s_sd.policy.maximum_storage_bytes;
    if (low_space) {
        portENTER_CRITICAL(&s_stats_lock);
        ++s_sd.stats.low_space_events;
        ++s_sd.stats.full_card_events;
        portEXIT_CRITICAL(&s_stats_lock);
        bool paused = frame_pipeline_set_sink_accepting(
                FRAME_SINK_SD, false, true);
        portENTER_CRITICAL(&s_stats_lock);
        s_sd.stats.intake_paused = paused;
        portEXIT_CRITICAL(&s_stats_lock);
        if (!paused) {
            ++s_sd.qualifying_failure_count;
            s_sd.cleanup_exhausted = true;
            return false;
        }
    }
    uint32_t deleted = 0U;
    while ((low_space || over_retention) &&
            deleted < SD_RETENTION_DELETE_LIMIT) {
        char oldest_path[SD_PATH_BYTES];
        uint64_t oldest_bytes = 0U;
        if (!find_oldest_locked(oldest_path, sizeof(oldest_path),
                                &oldest_bytes) || unlink(oldest_path) != 0) {
            int saved_errno = errno;
            portENTER_CRITICAL(&s_stats_lock);
            ++s_sd.stats.retention_failures;
            ++s_sd.stats.cleanup_failures;
            s_sd.stats.last_errno = saved_errno;
            portEXIT_CRITICAL(&s_stats_lock);
            s_sd.cleanup_exhausted = true;
            return false;
        }
        portENTER_CRITICAL(&s_stats_lock);
        ++s_sd.stats.retention_deletes;
        s_sd.stats.retention_deleted_bytes += oldest_bytes;
        if (s_sd.stats.tracked_file_count > 0U)
            --s_sd.stats.tracked_file_count;
        s_sd.stats.tracked_file_bytes =
                s_sd.stats.tracked_file_bytes >= oldest_bytes ?
                s_sd.stats.tracked_file_bytes - oldest_bytes : 0U;
        portEXIT_CRITICAL(&s_stats_lock);
        ++deleted;
        if (!update_filesystem_space_locked()) {
            s_sd.cleanup_exhausted = true;
            return false;
        }
        low_space = s_sd.stats.filesystem_free_bytes <
                s_sd.policy.minimum_free_bytes + (uint64_t)incoming;
        over_retention = s_sd.stats.tracked_file_bytes + incoming >
                s_sd.policy.maximum_storage_bytes;
    }
    if (low_space || over_retention) {
        portENTER_CRITICAL(&s_stats_lock);
        ++s_sd.stats.retention_rejections;
        ++s_sd.stats.cleanup_failures;
        portEXIT_CRITICAL(&s_stats_lock);
        s_sd.cleanup_exhausted = true;
        return false;
    }
    s_sd.cleanup_exhausted = false;
    if (s_sd.stats.intake_paused) {
        bool resumed = frame_pipeline_set_sink_accepting(
                FRAME_SINK_SD, true, false);
        portENTER_CRITICAL(&s_stats_lock);
        s_sd.stats.intake_paused = !resumed;
        portEXIT_CRITICAL(&s_stats_lock);
        if (!resumed) {
            s_sd.cleanup_exhausted = true;
            return false;
        }
    }
    return true;
}

static bool verify_readback_locked(const char *path, const uint8_t *jpeg,
                                   size_t length)
{
    portENTER_CRITICAL(&s_stats_lock);
    ++s_sd.stats.readback_attempts;
    portEXIT_CRITICAL(&s_stats_lock);
    FILE *file = fopen(path, "rb");
    if (file == NULL) goto failed;
    uint8_t buffer[SD_READBACK_BUFFER_BYTES];
    size_t offset = 0U;
    bool equal = true;
    while (offset < length) {
        size_t requested = length - offset;
        if (requested > sizeof(buffer)) requested = sizeof(buffer);
        size_t received = fread(buffer, 1U, requested, file);
        if (received != requested || memcmp(buffer, jpeg + offset, received) != 0) {
            equal = false;
            break;
        }
        offset += received;
    }
    int extra = equal ? fgetc(file) : EOF;
    int close_result = fclose(file);
    if (equal && offset == length && extra == EOF && close_result == 0) {
        portENTER_CRITICAL(&s_stats_lock);
        ++s_sd.stats.readback_successes;
        portEXIT_CRITICAL(&s_stats_lock);
        return true;
    }
failed:
    portENTER_CRITICAL(&s_stats_lock);
    ++s_sd.stats.readback_failures;
    s_sd.stats.last_errno = errno;
    portEXIT_CRITICAL(&s_stats_lock);
    return false;
}

static bool write_jpeg_file_locked(const uint8_t *jpeg, size_t length,
                                   uint64_t captured_at_us)
{
    (void)captured_at_us;
    portENTER_CRITICAL(&s_stats_lock);
    s_sd.stats.last_errno = 0;
    portEXIT_CRITICAL(&s_stats_lock);
    if (!valid_jpeg(jpeg, length)) {
        portENTER_CRITICAL(&s_stats_lock);
        ++s_sd.stats.jpeg_validation_failures;
        portEXIT_CRITICAL(&s_stats_lock);
        return false;
    }
    if (!enforce_retention_locked(length)) return false;

    char temporary[SD_PATH_BYTES];
    char final[SD_PATH_BYTES];
    int descriptor = -1;
    uint32_t sequence = s_sd.next_sequence;
    for (uint32_t collision = 0U; collision < 32U; ++collision) {
        if (!make_path(temporary, sizeof(temporary), 'T', sequence, "TMP") ||
                !make_path(final, sizeof(final), 'C', sequence, "JPG"))
            return false;
        struct stat existing;
        if (stat(final, &existing) == 0) {
            sequence = (sequence + 1U) & SD_MAX_FILE_SEQUENCE;
            continue;
        }
        descriptor = open(temporary, O_WRONLY | O_CREAT | O_EXCL, 0600);
        if (descriptor >= 0) break;
        if (errno != EEXIST) break;
        sequence = (sequence + 1U) & SD_MAX_FILE_SEQUENCE;
    }
    if (descriptor < 0) {
        int saved_errno = errno;
        portENTER_CRITICAL(&s_stats_lock);
        ++s_sd.stats.open_failures;
        portEXIT_CRITICAL(&s_stats_lock);
        record_storage_errno(saved_errno);
        log_write_failure_bounded("open_temp", saved_errno);
        return false;
    }
    /* The ESP-IDF 5.3.2 newlib configuration used by this target implements
     * the VFS descriptor operations but fdopen() returns ENOSYS. Keep the
     * complete write/flush/close sequence on the descriptor API. */
    bool success = write_all_descriptor(descriptor, jpeg, length);
    int operation_errno = success ? 0 : errno;
    if (!success && operation_errno == 0) operation_errno = EIO;
    const char *failure_stage = success ? NULL : "write";
    if (!success) {
        portENTER_CRITICAL(&s_stats_lock);
        ++s_sd.stats.short_write_failures;
        portEXIT_CRITICAL(&s_stats_lock);
    }
    if (success && fsync(descriptor) != 0) {
        success = false;
        operation_errno = errno;
        failure_stage = "fsync";
        portENTER_CRITICAL(&s_stats_lock);
        ++s_sd.stats.fsync_failures;
        portEXIT_CRITICAL(&s_stats_lock);
    }
    if (close(descriptor) != 0) {
        if (operation_errno == 0) operation_errno = errno;
        if (failure_stage == NULL) failure_stage = "close";
        success = false;
        portENTER_CRITICAL(&s_stats_lock);
        ++s_sd.stats.close_failures;
        portEXIT_CRITICAL(&s_stats_lock);
    }
    if (!success) {
        (void)unlink(temporary);
        record_storage_errno(operation_errno);
        log_write_failure_bounded(failure_stage == NULL ?
                "descriptor_close" : failure_stage, operation_errno);
        return false;
    }
    if (rename(temporary, final) != 0) {
        int saved_errno = errno;
        (void)unlink(temporary);
        portENTER_CRITICAL(&s_stats_lock);
        ++s_sd.stats.rename_failures;
        portEXIT_CRITICAL(&s_stats_lock);
        record_storage_errno(saved_errno);
        log_write_failure_bounded("rename", saved_errno);
        return false;
    }
    if (!verify_readback_locked(final, jpeg, length)) {
        (void)unlink(final);
        return false;
    }

    s_sd.next_sequence = (sequence + 1U) & SD_MAX_FILE_SEQUENCE;
    memcpy(s_sd.latest_path, final, strlen(final) + 1U);
    portENTER_CRITICAL(&s_stats_lock);
    ++s_sd.stats.tracked_file_count;
    s_sd.stats.tracked_file_bytes += length;
    s_sd.stats.latest_sequence = sequence;
    portEXIT_CRITICAL(&s_stats_lock);
    (void)update_filesystem_space_locked();
    return true;
}

static bool attempt_format_recovery_locked(const uint8_t *jpeg, size_t length,
                                           uint64_t captured_at_us)
{
    storage_format_gate_t gate = {
        .ownership_marker_present = s_sd.stats.ownership_marker_present,
        .cleanup_exhausted = s_sd.cleanup_exhausted,
        .filesystem_corrupt = s_sd.filesystem_corrupt,
        .all_files_closed = true,
        /* Prospective only. The pipeline gate below must make this true again
         * before the destructive API is called. */
        .jobs_drained = true,
        .card_present = s_sd.card != NULL &&
                sdmmc_get_status(s_sd.card) == ESP_OK,
        .bus_exclusive = true,
        .attempted_this_boot = s_sd.format_attempted_this_boot,
        .qualifying_failure_count = s_sd.qualifying_failure_count,
    };
    if (!storage_format_should_attempt(&s_sd.policy, &gate)) return false;

    bool intake_stopped = frame_pipeline_set_sink_accepting(
            FRAME_SINK_SD, false, true);
    portENTER_CRITICAL(&s_stats_lock);
    s_sd.stats.intake_paused = intake_stopped;
    portEXIT_CRITICAL(&s_stats_lock);
    gate.jobs_drained = intake_stopped;
    gate.card_present = s_sd.card != NULL &&
            sdmmc_get_status(s_sd.card) == ESP_OK;
    if (!storage_format_should_attempt(&s_sd.policy, &gate)) {
        if (intake_stopped) {
            (void)frame_pipeline_set_sink_accepting(FRAME_SINK_SD, true, false);
            portENTER_CRITICAL(&s_stats_lock);
            s_sd.stats.intake_paused = false;
            portEXIT_CRITICAL(&s_stats_lock);
        }
        return false;
    }

    s_sd.format_attempted_this_boot = true;
    portENTER_CRITICAL(&s_stats_lock);
    ++s_sd.stats.format_attempts;
    portEXIT_CRITICAL(&s_stats_lock);
    ESP_LOGW(TAG,
             "Qualified SD recovery accepted: intake stopped, queued jobs dropped, files closed, marker verified; installed FAT API performs internal unmount/format/remount once");
    esp_vfs_fat_mount_config_t format_config = {
        .format_if_mount_failed = false,
        .max_files = 4,
        .allocation_unit_size = 0,
        .disk_status_check_enable = true,
        .use_one_fat = false,
    };
    esp_err_t format_error = esp_vfs_fat_sdcard_format_cfg(
            SD_MOUNT_POINT, s_sd.card, &format_config);
    portENTER_CRITICAL(&s_stats_lock);
    ++s_sd.stats.format_remounts;
    portEXIT_CRITICAL(&s_stats_lock);

    bool verified = false;
    if (format_error == ESP_OK) {
        s_sd.next_sequence = 0U;
        s_sd.latest_path[0] = '\0';
        portENTER_CRITICAL(&s_stats_lock);
        s_sd.stats.tracked_file_count = 0U;
        s_sd.stats.tracked_file_bytes = 0U;
        s_sd.stats.latest_sequence = 0U;
        s_sd.stats.mounted = true;
        portEXIT_CRITICAL(&s_stats_lock);
        if (scan_directory_locked()) {
            s_sd.format_recovery_active = true;
            verified = write_jpeg_file_locked(jpeg, length, captured_at_us);
            s_sd.format_recovery_active = false;
        }
    }

    portENTER_CRITICAL(&s_stats_lock);
    if (verified) {
        ++s_sd.stats.format_successes;
        ++s_sd.stats.format_verification_successes;
        s_sd.stats.degraded = false;
    } else {
        ++s_sd.stats.format_failures;
        ++s_sd.stats.format_verification_failures;
    }
    portEXIT_CRITICAL(&s_stats_lock);
    if (!verified) {
        ESP_LOGE(TAG,
                 "SD format/remount/write/readback recovery failed: api=%s (0x%x); SD remains degraded and no repeat format is allowed this boot",
                 esp_err_to_name(format_error), (unsigned)format_error);
        set_degraded(true);
        return false;
    }

    set_ready(true);
    (void)frame_pipeline_set_sink_accepting(FRAME_SINK_SD, true, false);
    portENTER_CRITICAL(&s_stats_lock);
    s_sd.stats.intake_paused = false;
    portEXIT_CRITICAL(&s_stats_lock);
    ESP_LOGW(TAG,
             "SD recovery verified with one real JPEG byte-for-byte readback; intake resumed");
    return true;
}

static bool write_jpeg_locked(const uint8_t *jpeg, size_t length,
                              uint64_t captured_at_us)
{
    bool success = write_jpeg_file_locked(jpeg, length, captured_at_us);
    if (success) {
        s_sd.qualifying_failure_count = 0U;
        return true;
    }
    if (s_sd.format_recovery_active) return false;
    if (s_sd.stats.last_errno == ENOSPC) {
        /* Re-run camera-owned cleanup after a real ENOSPC so the format gate
         * knows whether the configured reserve can actually be restored. */
        (void)enforce_retention_locked(length);
    }
    return attempt_format_recovery_locked(jpeg, length, captured_at_us);
}

static void handle_media_failure_locked(void)
{
    portENTER_CRITICAL(&s_stats_lock);
    ++s_sd.stats.removal_or_io_events;
    portEXIT_CRITICAL(&s_stats_lock);
    unmount_locked();
    s_sd.next_remount_ms = (uint64_t)esp_timer_get_time() / 1000ULL +
            SD_REMOUNT_BACKOFF_MS;
}

static bool sd_sink_handler(const uint8_t *jpeg, size_t length,
                            uint64_t captured_at_us, uint32_t timeout_ms,
                            void *context)
{
    (void)context;
    if (xSemaphoreTake(s_sd.mutex, pdMS_TO_TICKS(timeout_ms)) != pdTRUE) {
        portENTER_CRITICAL(&s_stats_lock);
        ++s_sd.stats.write_failures;
        portEXIT_CRITICAL(&s_stats_lock);
        return false;
    }
    uint64_t now_ms = (uint64_t)esp_timer_get_time() / 1000ULL;
    if (s_sd.stats.degraded) {
        xSemaphoreGive(s_sd.mutex);
        return false;
    }
    if (!s_sd.stats.mounted) {
        if (s_sd.stats.permanent_mount_failure ||
                s_sd.stats.remount_sequences >= SD_MAX_REMOUNT_SEQUENCES ||
                now_ms < s_sd.next_remount_ms) {
            xSemaphoreGive(s_sd.mutex);
            return false;
        }
        portENTER_CRITICAL(&s_stats_lock);
        ++s_sd.stats.remount_sequences;
        portEXIT_CRITICAL(&s_stats_lock);
        if (!mount_bounded_locked()) {
            s_sd.next_remount_ms = now_ms + SD_REMOUNT_BACKOFF_MS;
            xSemaphoreGive(s_sd.mutex);
            return false;
        }
    }

    if (!storage_policy_due(s_sd.policy.policy, captured_at_us / 1000ULL,
            s_sd.last_attempt_ms, s_sd.policy.interval_ms, false)) {
        portENTER_CRITICAL(&s_stats_lock);
        ++s_sd.stats.policy_skips;
        portEXIT_CRITICAL(&s_stats_lock);
        xSemaphoreGive(s_sd.mutex);
        return true;
    }
    s_sd.last_attempt_ms = captured_at_us / 1000ULL;
    portENTER_CRITICAL(&s_stats_lock);
    ++s_sd.stats.write_attempts;
    portEXIT_CRITICAL(&s_stats_lock);
    uint64_t started_us = (uint64_t)esp_timer_get_time();
    bool success = write_jpeg_locked(jpeg, length, captured_at_us);
    uint32_t latency_ms = (uint32_t)(((uint64_t)esp_timer_get_time() -
            started_us) / 1000ULL);
    portENTER_CRITICAL(&s_stats_lock);
    s_sd.stats.last_write_latency_ms = latency_ms;
    if (latency_ms > s_sd.stats.maximum_write_latency_ms)
        s_sd.stats.maximum_write_latency_ms = latency_ms;
    if (success) ++s_sd.stats.write_successes;
    else ++s_sd.stats.write_failures;
    int last_errno = s_sd.stats.last_errno;
    portEXIT_CRITICAL(&s_stats_lock);
    if (!success && s_sd.cleanup_exhausted &&
            !s_sd.format_attempted_this_boot) {
        ESP_LOGE(TAG,
                 "Camera-owned cleanup could not restore the configured reserve; SD intake remains stopped and storage is degraded");
        set_degraded(true);
    }
    if (!success && (last_errno == EIO || last_errno == ENODEV))
        handle_media_failure_locked();
    xSemaphoreGive(s_sd.mutex);
    return success;
}

bool storage_sd_start(const sd_sink_policy_t *policy)
{
    if (policy == NULL || !sd_sink_policy_is_valid(policy)) {
        ESP_LOGE(TAG, "Invalid SD recording policy; sink remains disabled");
        return false;
    }
    if (!policy->enabled) {
        ESP_LOGI(TAG, "SD recording policy disabled; card is not mounted or modified");
        return true;
    }
    if (policy->policy == STORAGE_RECORDING_EVENT) {
        ESP_LOGE(TAG,
                 "Event recording requested without an authorized event-source contract; SD sink remains fail-closed");
        return false;
    }
    if (s_sd.stats.configured) return false;
    s_sd.policy = *policy;
    s_sd.mutex = xSemaphoreCreateMutex();
    if (s_sd.mutex == NULL) return false;
    portENTER_CRITICAL(&s_stats_lock);
    s_sd.stats.configured = true;
    s_sd.stats.one_bit_mode = true;
    s_sd.stats.flash_led_conflict_avoided =
            BOARD_SDMMC_PIN_D1 == BOARD_FLASH_LED_PIN;
    s_sd.stats.retention_limit_bytes = policy->maximum_storage_bytes;
    s_sd.stats.minimum_free_bytes = policy->minimum_free_bytes;
    s_sd.stats.auto_format_on_full = policy->auto_format_on_full;
    s_sd.stats.format_failure_limit = policy->format_failure_limit;
    portEXIT_CRITICAL(&s_stats_lock);

    if (xSemaphoreTake(s_sd.mutex, portMAX_DELAY) == pdTRUE) {
        (void)mount_bounded_locked();
        xSemaphoreGive(s_sd.mutex);
    }
    if (s_sd.stats.permanent_mount_failure) {
        ESP_LOGE(TAG,
                 "SD sink stopped after unsupported/damaged filesystem result; no worker or further mount retries will run");
        return false;
    }
    frame_sink_config_t sink = {
        .sink = FRAME_SINK_SD,
        .task_name = "camera_sd_sink",
        .handler = sd_sink_handler,
        .context = &s_sd,
        .timeout_ms = SD_SINK_TIMEOUT_MS,
    };
    if (!frame_pipeline_register_sink(&sink)) {
        ESP_LOGE(TAG, "Could not register the independent SD frame worker");
        return false;
    }
    return s_sd.stats.mounted || !s_sd.stats.permanent_mount_failure;
}

bool storage_sd_is_ready(void)
{
    bool ready;
    portENTER_CRITICAL(&s_stats_lock);
    ready = s_sd.stats.ready;
    portEXIT_CRITICAL(&s_stats_lock);
    return ready;
}

bool storage_sd_copy_latest(uint8_t **jpeg, size_t *length)
{
    if (jpeg == NULL || length == NULL || s_sd.mutex == NULL) return false;
    *jpeg = NULL;
    *length = 0U;
    if (xSemaphoreTake(s_sd.mutex, pdMS_TO_TICKS(SD_SINK_TIMEOUT_MS)) != pdTRUE)
        return false;
    if (!s_sd.stats.ready || s_sd.latest_path[0] == '\0') {
        xSemaphoreGive(s_sd.mutex);
        return false;
    }
    struct stat status;
    if (stat(s_sd.latest_path, &status) != 0 || status.st_size < 4 ||
            (uint64_t)status.st_size > CAMERA_MAX_JPEG_BYTES) {
        xSemaphoreGive(s_sd.mutex);
        return false;
    }
    size_t file_length = (size_t)status.st_size;
    uint8_t *copy = heap_caps_malloc(file_length,
            MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    FILE *file = copy == NULL ? NULL : fopen(s_sd.latest_path, "rb");
    bool success = file != NULL &&
            fread(copy, 1U, file_length, file) == file_length &&
            fgetc(file) == EOF;
    if (file != NULL && fclose(file) != 0) success = false;
    if (success) success = valid_jpeg(copy, file_length);
    xSemaphoreGive(s_sd.mutex);
    if (!success) {
        free(copy);
        return false;
    }
    *jpeg = copy;
    *length = file_length;
    return true;
}

void storage_sd_get_stats(storage_sd_stats_t *stats)
{
    if (stats == NULL) return;
    portENTER_CRITICAL(&s_stats_lock);
    *stats = s_sd.stats;
    portEXIT_CRITICAL(&s_stats_lock);
}
