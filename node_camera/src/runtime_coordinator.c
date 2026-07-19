#include "runtime_coordinator.h"

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"

#define TAG "RUNTIME_COORD"

static EventGroupHandle_t s_events;
static runtime_coordinator_stats_t s_stats;
static portMUX_TYPE s_stats_lock = portMUX_INITIALIZER_UNLOCKED;

const char *runtime_coordinator_state_name(runtime_state_t state)
{
    switch (state) {
    case RUNTIME_STATE_BOOT: return "boot";
    case RUNTIME_STATE_LOCAL_CAMERA: return "local_camera";
    case RUNTIME_STATE_BLE_BOOTSTRAP: return "ble_bootstrap";
    case RUNTIME_STATE_CONFIGURATION_COMMITTED: return "configuration_committed";
    case RUNTIME_STATE_BLE_SHUTDOWN: return "ble_shutdown";
    case RUNTIME_STATE_WIFI_STARTING: return "wifi_starting";
    case RUNTIME_STATE_WIFI_WAIT_IP: return "wifi_wait_ip";
    case RUNTIME_STATE_NETWORK_READY: return "network_ready";
    case RUNTIME_STATE_DEGRADED: return "degraded";
    default: return "invalid";
    }
}

static bool transition_allowed(runtime_state_t current, runtime_state_t next)
{
    if (current == next) return true;
    if (next == RUNTIME_STATE_DEGRADED) return true;
    switch (current) {
    case RUNTIME_STATE_BOOT:
        return next == RUNTIME_STATE_LOCAL_CAMERA;
    case RUNTIME_STATE_LOCAL_CAMERA:
        return next == RUNTIME_STATE_BLE_BOOTSTRAP ||
                next == RUNTIME_STATE_WIFI_STARTING;
    case RUNTIME_STATE_BLE_BOOTSTRAP:
        return next == RUNTIME_STATE_CONFIGURATION_COMMITTED ||
                next == RUNTIME_STATE_LOCAL_CAMERA;
    case RUNTIME_STATE_CONFIGURATION_COMMITTED:
        return next == RUNTIME_STATE_BLE_SHUTDOWN;
    case RUNTIME_STATE_BLE_SHUTDOWN:
        return next == RUNTIME_STATE_WIFI_STARTING;
    case RUNTIME_STATE_WIFI_STARTING:
        return next == RUNTIME_STATE_WIFI_WAIT_IP;
    case RUNTIME_STATE_WIFI_WAIT_IP:
        return next == RUNTIME_STATE_NETWORK_READY ||
                next == RUNTIME_STATE_WIFI_STARTING;
    case RUNTIME_STATE_NETWORK_READY:
        return next == RUNTIME_STATE_WIFI_WAIT_IP;
    case RUNTIME_STATE_DEGRADED:
        return next == RUNTIME_STATE_LOCAL_CAMERA ||
                next == RUNTIME_STATE_BLE_BOOTSTRAP ||
                next == RUNTIME_STATE_WIFI_STARTING ||
                next == RUNTIME_STATE_WIFI_WAIT_IP ||
                next == RUNTIME_STATE_NETWORK_READY;
    default:
        return false;
    }
}

bool runtime_coordinator_init(void)
{
    if (s_events != NULL) return true;
    s_events = xEventGroupCreate();
    if (s_events == NULL) {
        ESP_LOGE(TAG, "Could not allocate runtime event group");
        return false;
    }
    return true;
}

bool runtime_coordinator_transition(runtime_state_t next)
{
    runtime_state_t before;
    bool allowed;
    portENTER_CRITICAL(&s_stats_lock);
    before = s_stats.state;
    allowed = transition_allowed(before, next);
    if (allowed && before != next) {
        s_stats.state = next;
        ++s_stats.transition_count;
        ++s_stats.forward_progress;
        s_stats.last_progress_ms = (uint64_t)esp_timer_get_time() / 1000ULL;
    } else if (!allowed) {
        ++s_stats.invalid_transition_count;
    }
    portEXIT_CRITICAL(&s_stats_lock);
    if (!allowed) {
        ESP_LOGE(TAG, "Rejected runtime transition %s -> %s",
                 runtime_coordinator_state_name(before),
                 runtime_coordinator_state_name(next));
    } else if (before != next) {
        ESP_LOGI(TAG, "Runtime transition %s -> %s",
                 runtime_coordinator_state_name(before),
                 runtime_coordinator_state_name(next));
    }
    return allowed;
}

void runtime_coordinator_note_progress(void)
{
    portENTER_CRITICAL(&s_stats_lock);
    ++s_stats.forward_progress;
    s_stats.last_progress_ms = (uint64_t)esp_timer_get_time() / 1000ULL;
    portEXIT_CRITICAL(&s_stats_lock);
}

void runtime_coordinator_note_watchdog_subscription(bool success)
{
    portENTER_CRITICAL(&s_stats_lock);
    if (success) ++s_stats.watchdog_subscription_count;
    else ++s_stats.watchdog_error_count;
    portEXIT_CRITICAL(&s_stats_lock);
}

void runtime_coordinator_note_watchdog_reset(bool success)
{
    portENTER_CRITICAL(&s_stats_lock);
    if (success) ++s_stats.watchdog_reset_count;
    else ++s_stats.watchdog_error_count;
    portEXIT_CRITICAL(&s_stats_lock);
}

void runtime_coordinator_set(runtime_event_t event, bool active)
{
    if (s_events == NULL && !runtime_coordinator_init()) return;
    EventBits_t before = xEventGroupGetBits(s_events);
    if (active) {
        xEventGroupSetBits(s_events, (EventBits_t)event);
    } else {
        xEventGroupClearBits(s_events, (EventBits_t)event);
    }
    EventBits_t after = xEventGroupGetBits(s_events);
    if (after != before) {
        portENTER_CRITICAL(&s_stats_lock);
        ++s_stats.transition_count;
        ++s_stats.forward_progress;
        s_stats.last_progress_ms = (uint64_t)esp_timer_get_time() / 1000ULL;
        s_stats.events = (uint32_t)after;
        portEXIT_CRITICAL(&s_stats_lock);
    }
}

uint32_t runtime_coordinator_snapshot(void)
{
    return s_events == NULL ? 0U : (uint32_t)xEventGroupGetBits(s_events);
}

bool runtime_coordinator_wait(uint32_t events, bool require_all,
                              uint32_t timeout_ms, uint32_t *observed)
{
    if (s_events == NULL && !runtime_coordinator_init()) return false;
    EventBits_t bits = xEventGroupWaitBits(s_events, (EventBits_t)events,
            pdFALSE, require_all ? pdTRUE : pdFALSE, pdMS_TO_TICKS(timeout_ms));
    if (observed != NULL) *observed = (uint32_t)bits;
    bool matched = require_all ? ((bits & events) == events) :
            ((bits & events) != 0U);
    portENTER_CRITICAL(&s_stats_lock);
    ++s_stats.wait_count;
    if (!matched) ++s_stats.wait_timeout_count;
    portEXIT_CRITICAL(&s_stats_lock);
    return matched;
}

void runtime_coordinator_get_stats(runtime_coordinator_stats_t *stats)
{
    if (stats == NULL) return;
    portENTER_CRITICAL(&s_stats_lock);
    *stats = s_stats;
    portEXIT_CRITICAL(&s_stats_lock);
    stats->events = runtime_coordinator_snapshot();
}
