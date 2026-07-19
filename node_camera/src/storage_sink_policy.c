#include "storage_sink_policy.h"

#include <ctype.h>
#include <string.h>

static bool terminated_nonempty(const char *value, size_t capacity)
{
    return value != NULL && capacity > 1U && value[0] != '\0' &&
            memchr(value, '\0', capacity) != NULL;
}

bool sd_sink_policy_is_valid(const sd_sink_policy_t *policy)
{
    if (policy == NULL) return false;
    if (!policy->enabled) {
        return policy->policy == STORAGE_RECORDING_DISABLED &&
                !policy->auto_format_on_full;
    }
    if (policy->policy == STORAGE_RECORDING_DISABLED ||
            policy->policy > STORAGE_RECORDING_EVENT ||
            policy->maximum_storage_bytes == 0U ||
            policy->minimum_free_bytes == 0U ||
            policy->format_failure_limit == 0U ||
            policy->format_failure_limit > STORAGE_MAX_FORMAT_FAILURE_LIMIT)
        return false;
    if (policy->policy == STORAGE_RECORDING_PERIODIC) {
        return policy->interval_ms > 0U;
    }
    return policy->interval_ms == 0U;
}

bool storage_format_should_attempt(const sd_sink_policy_t *policy,
                                   const storage_format_gate_t *gate)
{
    if (policy == NULL || gate == NULL || !sd_sink_policy_is_valid(policy) ||
            !policy->enabled || !policy->auto_format_on_full) return false;
    bool failure_triggered = gate->filesystem_corrupt ||
            gate->qualifying_failure_count >= policy->format_failure_limit;
    return gate->ownership_marker_present && gate->cleanup_exhausted &&
            failure_triggered && gate->all_files_closed && gate->jobs_drained &&
            gate->card_present && gate->bus_exclusive &&
            !gate->attempted_this_boot;
}

static bool upload_url_is_safe(const char *url)
{
    if (!terminated_nonempty(url, STORAGE_SERVER_URL_MAX_BYTES + 1U))
        return false;
    bool supported = strncmp(url, "http://", 7U) == 0 ||
            strncmp(url, "https://", 8U) == 0;
    if (!supported || strchr(url, '@') != NULL || strchr(url, '#') != NULL)
        return false;
    const char *authority = strstr(url, "://");
    return authority != NULL && authority[3] != '\0';
}

bool web_upload_policy_is_valid(const web_upload_policy_t *policy)
{
    if (policy == NULL) return false;
    if (!policy->enabled) {
        return policy->authentication == STORAGE_UPLOAD_AUTH_DISABLED;
    }
    return upload_url_is_safe(policy->server_url) &&
            policy->authentication == STORAGE_UPLOAD_AUTH_REFERENCE &&
            terminated_nonempty(policy->auth_reference,
                    STORAGE_AUTH_REFERENCE_MAX_BYTES + 1U) &&
            policy->timeout_ms > 0U && policy->timeout_ms <= 30000U &&
            policy->interval_ms > 0U &&
            policy->maximum_request_bytes > 0U &&
            policy->maximum_request_bytes <= STORAGE_REQUEST_MAX_BYTES &&
            policy->maximum_response_bytes > 0U &&
            policy->maximum_response_bytes <= STORAGE_RESPONSE_MAX_BYTES;
}

bool storage_policy_due(storage_recording_policy_t policy,
                        uint64_t now_ms, uint64_t last_attempt_ms,
                        uint32_t interval_ms, bool event_active)
{
    switch (policy) {
    case STORAGE_RECORDING_CONTINUOUS:
        return true;
    case STORAGE_RECORDING_PERIODIC:
        return interval_ms > 0U && (last_attempt_ms == 0U ||
                (now_ms < last_attempt_ms ||
                 now_ms - last_attempt_ms >= interval_ms));
    case STORAGE_RECORDING_EVENT:
        return event_active;
    default:
        return false;
    }
}

bool storage_relative_jpeg_path_is_safe(const char *path)
{
    if (path == NULL || path[0] == '\0' || path[0] == '/' ||
            strstr(path, "..") != NULL || strchr(path, '\\') != NULL)
        return false;
    size_t length = strlen(path);
    if (length < 5U || length > 96U || strcmp(path + length - 4U, ".jpg") != 0)
        return false;
    for (size_t index = 0; index < length; ++index) {
        unsigned char value = (unsigned char)path[index];
        if (!(isalnum(value) || value == '_' || value == '-' ||
              value == '/' || value == '.')) return false;
    }
    return true;
}

uint32_t storage_retry_backoff_ms(uint32_t consecutive_failures,
                                  uint32_t initial_ms,
                                  uint32_t maximum_ms)
{
    if (initial_ms == 0U || maximum_ms < initial_ms) return 0U;
    uint32_t delay = initial_ms;
    while (consecutive_failures-- > 0U && delay < maximum_ms) {
        if (delay > maximum_ms / 2U) return maximum_ms;
        delay *= 2U;
    }
    return delay > maximum_ms ? maximum_ms : delay;
}
