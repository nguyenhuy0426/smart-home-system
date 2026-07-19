#ifndef STORAGE_SINK_POLICY_H
#define STORAGE_SINK_POLICY_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define STORAGE_SERVER_URL_MAX_BYTES 191U
#define STORAGE_AUTH_REFERENCE_MAX_BYTES 31U
#define STORAGE_RESPONSE_MAX_BYTES 4096U
#define STORAGE_REQUEST_MAX_BYTES (192U * 1024U)
#define STORAGE_MIB_BYTES (1024ULL * 1024ULL)
#define STORAGE_DEFAULT_MIN_FREE_MIB 64U
#define STORAGE_DEFAULT_FORMAT_FAILURE_LIMIT 2U
#define STORAGE_MAX_FORMAT_FAILURE_LIMIT 16U

typedef enum {
    STORAGE_RECORDING_DISABLED = 0,
    STORAGE_RECORDING_CONTINUOUS,
    STORAGE_RECORDING_PERIODIC,
    STORAGE_RECORDING_EVENT,
} storage_recording_policy_t;

typedef enum {
    STORAGE_UPLOAD_AUTH_DISABLED = 0,
    STORAGE_UPLOAD_AUTH_REFERENCE,
} storage_upload_auth_t;

typedef struct {
    bool enabled;
    storage_recording_policy_t policy;
    uint32_t interval_ms;
    uint64_t maximum_storage_bytes;
    uint64_t minimum_free_bytes;
    bool auto_format_on_full;
    uint8_t format_failure_limit;
} sd_sink_policy_t;

typedef struct {
    bool ownership_marker_present;
    bool cleanup_exhausted;
    bool filesystem_corrupt;
    bool all_files_closed;
    bool jobs_drained;
    bool card_present;
    bool bus_exclusive;
    bool attempted_this_boot;
    uint32_t qualifying_failure_count;
} storage_format_gate_t;

typedef struct {
    bool enabled;
    char server_url[STORAGE_SERVER_URL_MAX_BYTES + 1U];
    storage_upload_auth_t authentication;
    char auth_reference[STORAGE_AUTH_REFERENCE_MAX_BYTES + 1U];
    uint32_t timeout_ms;
    uint32_t interval_ms;
    size_t maximum_request_bytes;
    size_t maximum_response_bytes;
} web_upload_policy_t;

bool sd_sink_policy_is_valid(const sd_sink_policy_t *policy);
bool web_upload_policy_is_valid(const web_upload_policy_t *policy);
bool storage_policy_due(storage_recording_policy_t policy,
                        uint64_t now_ms, uint64_t last_attempt_ms,
                        uint32_t interval_ms, bool event_active);
bool storage_relative_jpeg_path_is_safe(const char *path);
bool storage_format_should_attempt(const sd_sink_policy_t *policy,
                                   const storage_format_gate_t *gate);
uint32_t storage_retry_backoff_ms(uint32_t consecutive_failures,
                                  uint32_t initial_ms,
                                  uint32_t maximum_ms);

#endif
