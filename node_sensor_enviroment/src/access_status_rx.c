#include "access_status_rx.h"

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"

#include <string.h>

#define TAG "ACCESS_STATUS_RX"

extern void display_request_immediate_render(void);

static portMUX_TYPE s_lock = portMUX_INITIALIZER_UNLOCKED;
static access_status_snapshot_t s_snapshot;
static int64_t s_received_at_ms;
static int8_t s_rssi;
static bool s_have_frame;
static bool s_started;

bool access_status_rx_start(void)
{
    s_started = true;
    ESP_LOGI(TAG, "access status rx initialized (BLE Mesh Vendor Model Group 0x%04X)",
            ACCESS_STATUS_LINK_GROUP_ADDR);
    return true;
}

void access_status_rx_feed(const access_status_snapshot_t *snapshot, int8_t rssi)
{
    if (snapshot == NULL) return;
    int64_t now_ms = esp_timer_get_time() / 1000;
    bool first;
    portENTER_CRITICAL(&s_lock);
    first = !s_have_frame;
    s_snapshot = *snapshot;
    s_received_at_ms = now_ms;
    s_rssi = rssi;
    s_have_frame = true;
    portEXIT_CRITICAL(&s_lock);
    if (first) {
        ESP_LOGI(TAG, "access node status link acquired via BLE Mesh rssi=%d seq=%u",
                rssi, (unsigned)snapshot->sequence);
    }
    display_request_immediate_render();
}

bool access_status_rx_get(access_status_snapshot_t *out, int64_t *age_ms)
{
    if (out == NULL) return false;
    bool have;
    int64_t received_at_ms;
    portENTER_CRITICAL(&s_lock);
    have = s_have_frame;
    *out = s_snapshot;
    received_at_ms = s_received_at_ms;
    portEXIT_CRITICAL(&s_lock);
    if (!have) {
        memset(out, 0, sizeof(*out));
        return false;
    }
    if (age_ms != NULL) *age_ms = (esp_timer_get_time() / 1000) - received_at_ms;
    return true;
}

int8_t access_status_rx_rssi(void)
{
    int8_t rssi;
    portENTER_CRITICAL(&s_lock);
    rssi = s_rssi;
    portEXIT_CRITICAL(&s_lock);
    return rssi;
}
