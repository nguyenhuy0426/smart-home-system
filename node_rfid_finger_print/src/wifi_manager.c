#include "wifi_manager.h"

#include "esp_event.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "esp_wifi.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"

#include <string.h>

#define TAG "WIFI_MANAGER"
#define WIFI_CONNECTED_BIT BIT0
#define INITIAL_RETRY_DELAY_MS 1000
#define MAX_RETRY_DELAY_MS 60000

static EventGroupHandle_t s_state_events;
static esp_timer_handle_t s_retry_timer;
static uint32_t s_retry_delay_ms = INITIAL_RETRY_DELAY_MS;
static bool s_initialized;
static bool s_init_attempted;
static bool s_credentials_configured;

static void retry_timer_callback(void *context)
{
    (void)context;
    if (!s_initialized || !s_credentials_configured || wifi_manager_is_connected()) return;
    esp_err_t error = esp_wifi_connect();
    ESP_LOGI(TAG, "reconnect attempt result=%s next_backoff_ms=%lu",
            esp_err_to_name(error), (unsigned long)s_retry_delay_ms);
}

static void schedule_retry(void)
{
    if (s_retry_timer == NULL || !s_credentials_configured) return;
    (void)esp_timer_stop(s_retry_timer);
    esp_err_t error = esp_timer_start_once(
            s_retry_timer, (uint64_t)s_retry_delay_ms * 1000ULL);
    if (error != ESP_OK) {
        ESP_LOGE(TAG, "could not schedule reconnect: %s", esp_err_to_name(error));
        return;
    }
    ESP_LOGW(TAG, "disconnected; asynchronous reconnect in %lu ms",
            (unsigned long)s_retry_delay_ms);
    s_retry_delay_ms = s_retry_delay_ms >= MAX_RETRY_DELAY_MS / 2
            ? MAX_RETRY_DELAY_MS : s_retry_delay_ms * 2;
}

static char s_ip_str[32] = {0};

static void event_handler(void *arg, esp_event_base_t event_base,
                          int32_t event_id, void *event_data)
{
    (void)arg;
    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED) {
        s_ip_str[0] = '\0';
        if (s_state_events != NULL) xEventGroupClearBits(s_state_events, WIFI_CONNECTED_BIT);
        schedule_retry();
    } else if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *event = (ip_event_got_ip_t *)event_data;
        snprintf(s_ip_str, sizeof(s_ip_str), IPSTR, IP2STR(&event->ip_info.ip));
        ESP_LOGI(TAG, "connected IP=%s", s_ip_str);
        if (s_state_events != NULL) xEventGroupSetBits(s_state_events, WIFI_CONNECTED_BIT);
        s_retry_delay_ms = INITIAL_RETRY_DELAY_MS;
        if (s_retry_timer != NULL) (void)esp_timer_stop(s_retry_timer);
        extern void start_webserver_if_needed(void);
        start_webserver_if_needed();
    }
}

bool wifi_manager_init(void)
{
    if (s_initialized) return true;
    if (s_init_attempted) return false;
    s_init_attempted = true;
    s_state_events = xEventGroupCreate();
    if (s_state_events == NULL) {
        ESP_LOGE(TAG, "state event-group allocation failed");
        return false;
    }

    esp_err_t error = esp_netif_init();
    if (error != ESP_OK && error != ESP_ERR_INVALID_STATE) goto fail;
    error = esp_event_loop_create_default();
    if (error != ESP_OK && error != ESP_ERR_INVALID_STATE) goto fail;
    if (esp_netif_create_default_wifi_sta() == NULL) {
        error = ESP_ERR_NO_MEM;
        goto fail;
    }

    wifi_init_config_t configuration = WIFI_INIT_CONFIG_DEFAULT();
    error = esp_wifi_init(&configuration);
    if (error != ESP_OK) goto fail;
    error = esp_event_handler_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
            &event_handler, NULL);
    if (error != ESP_OK) goto fail;
    error = esp_event_handler_register(IP_EVENT, IP_EVENT_STA_GOT_IP,
            &event_handler, NULL);
    if (error != ESP_OK) goto fail;

    esp_timer_create_args_t timer_args = {
        .callback = retry_timer_callback,
        .name = "wifi_retry",
    };
    error = esp_timer_create(&timer_args, &s_retry_timer);
    if (error != ESP_OK) goto fail;
    error = esp_wifi_set_mode(WIFI_MODE_STA);
    if (error != ESP_OK) goto fail;
    error = esp_wifi_start();
    if (error != ESP_OK) goto fail;

    s_initialized = true;
    ESP_LOGI(TAG, "initialized; reconnect callback is non-blocking, backoff=%u..%u ms",
            INITIAL_RETRY_DELAY_MS, MAX_RETRY_DELAY_MS);
    return true;

fail:
    ESP_LOGE(TAG, "initialization failed: %s; local peripherals continue",
            esp_err_to_name(error));
    return false;
}

bool wifi_manager_connect(const char *ssid, const char *password)
{
    if (!s_initialized || ssid == NULL || ssid[0] == '\0') {
        ESP_LOGE(TAG, "connect rejected: initialized=%d valid_ssid=%d",
                s_initialized, ssid != NULL && ssid[0] != '\0');
        return false;
    }

    wifi_config_t wifi_config = {
        .sta = {
            .threshold.authmode = WIFI_AUTH_WPA_WPA2_PSK,
            .pmf_cfg = {.capable = true, .required = false},
        },
    };
    /*
     * Not strlcpy: it always writes a NUL, so copying into the 32-octet
     * sta.ssid field silently truncated a legal 32-character SSID to 31 and the
     * join then failed against an AP that really does exist. esp_wifi reads
     * sta.ssid as 32 octets with no terminator required, and wifi_config is
     * zero-initialised above, so copy the exact length and refuse anything
     * longer than IEEE 802.11 allows rather than mangling it.
     */
    size_t ssid_length = strnlen(ssid, sizeof(wifi_config.sta.ssid) + 1);
    if (ssid_length > sizeof(wifi_config.sta.ssid)) {
        ESP_LOGE(TAG, "connect rejected: ssid length %u exceeds 32 octets",
                (unsigned)ssid_length);
        return false;
    }
    memcpy(wifi_config.sta.ssid, ssid, ssid_length);
    strlcpy((char *)wifi_config.sta.password,
            password == NULL ? "" : password, sizeof(wifi_config.sta.password));
    esp_err_t error = esp_wifi_set_config(WIFI_IF_STA, &wifi_config);
    if (error != ESP_OK) {
        ESP_LOGE(TAG, "station configuration failed: %s", esp_err_to_name(error));
        return false;
    }
    s_credentials_configured = true;
    s_retry_delay_ms = INITIAL_RETRY_DELAY_MS;
    error = esp_wifi_connect();
    /* The SSID is provisioned material and must not reach the serial log --
     * the log is readable by anyone with physical access to the USB port. */
    ESP_LOGI(TAG, "connect requested result=%s", esp_err_to_name(error));
    return error == ESP_OK;
}

void wifi_manager_disconnect(void)
{
    s_credentials_configured = false;
    if (s_retry_timer != NULL) (void)esp_timer_stop(s_retry_timer);
    if (s_initialized) (void)esp_wifi_disconnect();
    if (s_state_events != NULL) xEventGroupClearBits(s_state_events, WIFI_CONNECTED_BIT);
}

bool wifi_manager_is_connected(void)
{
    return s_state_events != NULL &&
            (xEventGroupGetBits(s_state_events) & WIFI_CONNECTED_BIT) != 0;
}

bool wifi_manager_get_ip(char *out_ip, size_t max_len)
{
    if (out_ip == NULL || max_len == 0) return false;
    if (s_ip_str[0] != '\0') {
        strlcpy(out_ip, s_ip_str, max_len);
        return true;
    }
    return false;
}
