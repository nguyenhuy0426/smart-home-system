#include "access_status_tx.h"
#include "access_status_link.h"
#include "ble_mesh_handler.h"

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include <stdatomic.h>
#include <string.h>

#define TAG "ACCESS_STATUS_TX"

#define STATUS_TX_KEEPALIVE_MS 1000

static _Atomic uint8_t s_rfid_state = ACCESS_STATUS_MODULE_OFFLINE;
static _Atomic uint8_t s_fingerprint_state = ACCESS_STATUS_MODULE_OFFLINE;
static _Atomic uint8_t s_keypad_state = ACCESS_STATUS_MODULE_OFFLINE;
static _Atomic uint8_t s_keypad_digits;
static _Atomic uint8_t s_last_event_kind = ACCESS_STATUS_EVENT_NONE;
static _Atomic uint8_t s_last_event_result = ACCESS_STATUS_RESULT_NONE;
static _Atomic uint8_t s_flags;
static TaskHandle_t s_tx_task_handle;
static bool s_started;

void access_status_tx_notify_due(void)
{
    if (s_tx_task_handle != NULL) {
        xTaskNotifyGive(s_tx_task_handle);
    }
}

void access_status_tx_set_modules(access_status_module_state_t rfid,
                                  access_status_module_state_t fingerprint,
                                  access_status_module_state_t keypad)
{
    uint8_t old_r = atomic_exchange(&s_rfid_state, (uint8_t)rfid);
    uint8_t old_f = atomic_exchange(&s_fingerprint_state, (uint8_t)fingerprint);
    uint8_t old_k = atomic_exchange(&s_keypad_state, (uint8_t)keypad);
    if (old_r != (uint8_t)rfid || old_f != (uint8_t)fingerprint || old_k != (uint8_t)keypad) {
        access_status_tx_notify_due();
    }
}

void access_status_tx_set_keypad_digits(uint8_t count)
{
    uint8_t old = atomic_exchange(&s_keypad_digits, count);
    if (old != count) {
        access_status_tx_notify_due();
    }
}

void access_status_tx_set_last_event(access_status_event_kind_t kind,
                                     access_status_result_t result)
{
    uint8_t old_k = atomic_exchange(&s_last_event_kind, (uint8_t)kind);
    uint8_t old_r = atomic_exchange(&s_last_event_result, (uint8_t)result);
    if (old_k != (uint8_t)kind || old_r != (uint8_t)result) {
        access_status_tx_notify_due();
    }
}

void access_status_tx_set_flags(uint8_t flags)
{
    uint8_t old = atomic_exchange(&s_flags, flags);
    if (old != flags) {
        access_status_tx_notify_due();
    }
}

static void collect_snapshot(access_status_snapshot_t *snapshot, uint8_t sequence)
{
    int64_t uptime_s = esp_timer_get_time() / 1000000;
    snapshot->sequence = sequence;
    snapshot->rfid_state = atomic_load(&s_rfid_state);
    snapshot->fingerprint_state = atomic_load(&s_fingerprint_state);
    snapshot->keypad_state = atomic_load(&s_keypad_state);
    snapshot->keypad_digits = atomic_load(&s_keypad_digits);
    snapshot->last_event_kind = atomic_load(&s_last_event_kind);
    snapshot->last_event_result = atomic_load(&s_last_event_result);
    snapshot->uptime_s = (uint16_t)(uptime_s & 0xFFFF);
    snapshot->flags = atomic_load(&s_flags);
}

static bool snapshot_content_differs(const access_status_snapshot_t *a,
                                     const access_status_snapshot_t *b)
{
    return a->rfid_state != b->rfid_state ||
            a->fingerprint_state != b->fingerprint_state ||
            a->keypad_state != b->keypad_state ||
            a->keypad_digits != b->keypad_digits ||
            a->last_event_kind != b->last_event_kind ||
            a->last_event_result != b->last_event_result ||
            a->flags != b->flags;
}

static void status_tx_task(void *context)
{
    (void)context;
    ESP_LOGI(TAG, "event-driven status publisher started (BLE Mesh Group 0x%04X, keepalive=%d ms)",
            ACCESS_STATUS_LINK_GROUP_ADDR, STATUS_TX_KEEPALIVE_MS);

    access_status_snapshot_t previous;
    memset(&previous, 0, sizeof(previous));
    bool have_previous = false;
    uint8_t sequence = 0;
    int64_t last_sent_ms = 0;

    for (;;) {
        access_status_snapshot_t snapshot;
        collect_snapshot(&snapshot, sequence);
        int64_t now_ms = esp_timer_get_time() / 1000;
        bool due = !have_previous ||
                snapshot_content_differs(&snapshot, &previous) ||
                now_ms - last_sent_ms >= STATUS_TX_KEEPALIVE_MS;

        if (due && ble_mesh_handler_is_provisioned()) {
            uint8_t payload[ACCESS_STATUS_LINK_PAYLOAD_LEN];
            size_t encoded = access_status_link_encode_payload(&snapshot,
                    payload, sizeof(payload));
            if (encoded == ACCESS_STATUS_LINK_PAYLOAD_LEN) {
                if (ble_mesh_handler_publish_access_status(payload, encoded)) {
                    previous = snapshot;
                    have_previous = true;
                    last_sent_ms = now_ms;
                    sequence++;
                }
            }
        }
        /* Wait up to keepalive timeout or wake up instantly upon state change */
        (void)ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(STATUS_TX_KEEPALIVE_MS));
    }
}

bool access_status_tx_start(void)
{
    if (s_started) return true;
    if (xTaskCreatePinnedToCore(status_tx_task, "access_status_tx", 3072, NULL, 6,
            &s_tx_task_handle, 0) != pdPASS) {
        ESP_LOGE(TAG, "status publisher task creation failed");
        return false;
    }
    s_started = true;
    return true;
}
