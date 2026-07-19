#ifndef STORAGE_SD_H
#define STORAGE_SD_H

#include "storage_sink_policy.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    bool configured;
    bool mounted;
    bool ready;
    bool degraded;
    bool permanent_mount_failure;
    bool ownership_marker_present;
    bool intake_paused;
    bool one_bit_mode;
    bool flash_led_conflict_avoided;
    uint32_t mount_attempts;
    uint32_t mount_successes;
    uint32_t mount_failures;
    uint32_t mount_retry_count;
    int32_t last_mount_error;
    uint32_t directory_scan_count;
    uint32_t directory_scan_failures;
    uint32_t tracked_file_count;
    uint64_t tracked_file_bytes;
    uint64_t retention_limit_bytes;
    uint64_t minimum_free_bytes;
    bool auto_format_on_full;
    uint8_t format_failure_limit;
    uint32_t policy_skips;
    uint32_t write_attempts;
    uint32_t write_successes;
    uint32_t write_failures;
    uint32_t open_failures;
    uint32_t short_write_failures;
    uint32_t flush_failures;
    uint32_t fsync_failures;
    uint32_t close_failures;
    uint32_t rename_failures;
    uint32_t readback_attempts;
    uint32_t readback_successes;
    uint32_t readback_failures;
    uint32_t jpeg_validation_failures;
    uint32_t retention_deletes;
    uint64_t retention_deleted_bytes;
    uint32_t retention_failures;
    uint32_t retention_rejections;
    uint32_t low_space_events;
    uint32_t cleanup_failures;
    uint32_t full_card_events;
    uint32_t enospc_events;
    uint32_t format_attempts;
    uint32_t format_successes;
    uint32_t format_failures;
    uint32_t format_remounts;
    uint32_t format_verification_successes;
    uint32_t format_verification_failures;
    uint32_t removal_or_io_events;
    uint32_t remount_sequences;
    uint32_t latest_sequence;
    uint32_t last_write_latency_ms;
    uint32_t maximum_write_latency_ms;
    uint64_t card_capacity_bytes;
    uint64_t filesystem_total_bytes;
    uint64_t filesystem_free_bytes;
    int32_t last_errno;
} storage_sd_stats_t;

bool storage_sd_start(const sd_sink_policy_t *policy);
bool storage_sd_is_ready(void);
bool storage_sd_copy_latest(uint8_t **jpeg, size_t *length);
void storage_sd_get_stats(storage_sd_stats_t *stats);

#endif
