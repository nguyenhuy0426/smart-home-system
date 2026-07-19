#ifndef RUNTIME_COORDINATOR_H
#define RUNTIME_COORDINATOR_H

#include <stdbool.h>
#include <stdint.h>

typedef enum {
    RUNTIME_EVENT_CAMERA_READY = 1U << 0,
    RUNTIME_EVENT_BLE_STARTING = 1U << 1,
    RUNTIME_EVENT_BLE_READY = 1U << 2,
    RUNTIME_EVENT_BLE_STOPPING = 1U << 3,
    RUNTIME_EVENT_WIFI_STARTING = 1U << 4,
    RUNTIME_EVENT_WIFI_GOT_IP = 1U << 5,
    RUNTIME_EVENT_WIFI_FAILED = 1U << 6,
    RUNTIME_EVENT_PORTAL_ACTIVE = 1U << 7,
    RUNTIME_EVENT_RTSP_READY = 1U << 8,
    RUNTIME_EVENT_STORAGE_READY = 1U << 9,
    RUNTIME_EVENT_RECONFIGURE_REQUEST = 1U << 10,
    RUNTIME_EVENT_SHUTDOWN_REQUEST = 1U << 11,
} runtime_event_t;

typedef enum {
    RUNTIME_STATE_BOOT = 0,
    RUNTIME_STATE_LOCAL_CAMERA,
    RUNTIME_STATE_BLE_BOOTSTRAP,
    RUNTIME_STATE_CONFIGURATION_COMMITTED,
    RUNTIME_STATE_BLE_SHUTDOWN,
    RUNTIME_STATE_WIFI_STARTING,
    RUNTIME_STATE_WIFI_WAIT_IP,
    RUNTIME_STATE_NETWORK_READY,
    RUNTIME_STATE_DEGRADED,
} runtime_state_t;

typedef struct {
    uint32_t events;
    uint32_t transition_count;
    uint32_t wait_count;
    uint32_t wait_timeout_count;
    uint32_t forward_progress;
    uint32_t invalid_transition_count;
    uint32_t watchdog_subscription_count;
    uint32_t watchdog_reset_count;
    uint32_t watchdog_error_count;
    uint64_t last_progress_ms;
    runtime_state_t state;
} runtime_coordinator_stats_t;

bool runtime_coordinator_init(void);
void runtime_coordinator_set(runtime_event_t event, bool active);
bool runtime_coordinator_transition(runtime_state_t next);
const char *runtime_coordinator_state_name(runtime_state_t state);
void runtime_coordinator_note_progress(void);
void runtime_coordinator_note_watchdog_subscription(bool success);
void runtime_coordinator_note_watchdog_reset(bool success);
uint32_t runtime_coordinator_snapshot(void);
bool runtime_coordinator_wait(uint32_t events, bool require_all,
                              uint32_t timeout_ms, uint32_t *observed);
void runtime_coordinator_get_stats(runtime_coordinator_stats_t *stats);

#endif
