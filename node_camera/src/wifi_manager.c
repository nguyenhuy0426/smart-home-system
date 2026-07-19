#include "wifi_manager.h"
#include "runtime_coordinator.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/task.h"
#include "lwip/inet.h"
#include <stdlib.h>
#include <stdio.h>
#include <string.h>

#define TAG "WIFI_MANAGER"
#define MIN_RETRY_DELAY_MS 1000U
#define MAX_RETRY_DELAY_MS 60000U
#define CONNECT_RESULT_TIMEOUT_MS 15000U
#define WIFI_CONNECTED_BIT BIT0
#define WIFI_SHOULD_CONNECT_BIT BIT1
#define WIFI_RETRY_EXHAUSTED_BIT BIT2
#define WIFI_AP_ACTIVE_BIT BIT3

static char s_ssid[33] = {0};
static char s_pass[65] = {0};
static TaskHandle_t s_retry_task;
static EventGroupHandle_t s_wifi_events;
static bool s_init_attempted;
static esp_netif_t *s_sta_netif;
static esp_netif_t *s_ap_netif;
static portMUX_TYPE s_stats_lock = portMUX_INITIALIZER_UNLOCKED;
static wifi_manager_stats_t s_stats = {
    .current_retry_delay_ms = MIN_RETRY_DELAY_MS,
};

static void mark_retry_exhausted(void)
{
    bool newly_exhausted = false;
    portENTER_CRITICAL(&s_stats_lock);
    if (s_stats.should_connect) {
        s_stats.should_connect = false;
        ++s_stats.retry_exhausted_count;
        newly_exhausted = true;
    }
    portEXIT_CRITICAL(&s_stats_lock);
    if (!newly_exhausted || s_wifi_events == NULL) return;
    xEventGroupClearBits(s_wifi_events, WIFI_SHOULD_CONNECT_BIT);
    xEventGroupSetBits(s_wifi_events, WIFI_RETRY_EXHAUSTED_BIT);
    runtime_coordinator_set(RUNTIME_EVENT_WIFI_FAILED, true);
    ESP_LOGW(TAG,
             "Bounded Wi-Fi connection policy exhausted; secure local provisioning may start");
}

static bool reserve_connection_attempt(void)
{
    bool available;
    portENTER_CRITICAL(&s_stats_lock);
    available = s_stats.connection_attempt_limit == 0 ||
            s_stats.current_connection_attempt <
                    s_stats.connection_attempt_limit;
    if (available) ++s_stats.current_connection_attempt;
    portEXIT_CRITICAL(&s_stats_lock);
    if (!available) mark_retry_exhausted();
    return available;
}

static EventBits_t wifi_event_bits(void)
{
    return s_wifi_events == NULL ? 0 : xEventGroupGetBits(s_wifi_events);
}

static void record_connect_result(bool retry, esp_err_t error)
{
    portENTER_CRITICAL(&s_stats_lock);
    ++s_stats.connect_attempt_count;
    if (retry) ++s_stats.retry_attempt_count;
    if (error != ESP_OK) ++s_stats.connect_call_failure_count;
    portEXIT_CRITICAL(&s_stats_lock);
}

static esp_err_t request_connection(bool retry)
{
    if (!reserve_connection_attempt()) return ESP_ERR_INVALID_STATE;
    esp_err_t error = esp_wifi_connect();
    record_connect_result(retry, error);
    if (error != ESP_OK) {
        ESP_LOGE(TAG, "%s connect request failed: %s",
                 retry ? "Retry" : "Initial",
                 esp_err_to_name(error));
    }
    return error;
}

static uint32_t retry_delay_ms(void)
{
    portENTER_CRITICAL(&s_stats_lock);
    uint32_t delay_ms = s_stats.current_retry_delay_ms;
    portEXIT_CRITICAL(&s_stats_lock);
    return delay_ms;
}

static void advance_retry_delay(void)
{
    portENTER_CRITICAL(&s_stats_lock);
    uint32_t current = s_stats.current_retry_delay_ms;
    s_stats.current_retry_delay_ms = current >= MAX_RETRY_DELAY_MS / 2U ?
            MAX_RETRY_DELAY_MS : current * 2U;
    portEXIT_CRITICAL(&s_stats_lock);
}

static void reset_retry_delay(void)
{
    portENTER_CRITICAL(&s_stats_lock);
    s_stats.current_retry_delay_ms = MIN_RETRY_DELAY_MS;
    portEXIT_CRITICAL(&s_stats_lock);
}

static void reconnect_task(void *context)
{
    (void)context;
    while (true) {
        (void)ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        portENTER_CRITICAL(&s_stats_lock);
        ++s_stats.retry_wakeup_count;
        portEXIT_CRITICAL(&s_stats_lock);

        while ((wifi_event_bits() & WIFI_SHOULD_CONNECT_BIT) != 0 &&
                (wifi_event_bits() & WIFI_CONNECTED_BIT) == 0) {
            uint32_t delay_ms = retry_delay_ms();
            ESP_LOGW(TAG, "Wi-Fi retry pending in %u ms", (unsigned)delay_ms);
            vTaskDelay(pdMS_TO_TICKS(delay_ms));
            EventBits_t bits = wifi_event_bits();
            if ((bits & WIFI_SHOULD_CONNECT_BIT) == 0 ||
                    (bits & WIFI_CONNECTED_BIT) != 0) {
                break;
            }

            esp_err_t error = request_connection(true);
            if ((wifi_event_bits() & WIFI_RETRY_EXHAUSTED_BIT) != 0) break;
            advance_retry_delay();
            if (error != ESP_OK) continue;

            EventBits_t result = xEventGroupWaitBits(s_wifi_events,
                    WIFI_CONNECTED_BIT | WIFI_RETRY_EXHAUSTED_BIT,
                    pdFALSE, pdFALSE,
                    pdMS_TO_TICKS(CONNECT_RESULT_TIMEOUT_MS));
            if ((result & WIFI_CONNECTED_BIT) != 0 ||
                    (result & WIFI_RETRY_EXHAUSTED_BIT) != 0 ||
                    (result & WIFI_SHOULD_CONNECT_BIT) == 0) {
                break;
            }
            portENTER_CRITICAL(&s_stats_lock);
            ++s_stats.retry_timeout_count;
            portEXIT_CRITICAL(&s_stats_lock);
            ESP_LOGW(TAG,
                     "Wi-Fi retry produced no Got-IP event within %u ms; retry remains armed",
                     (unsigned)CONNECT_RESULT_TIMEOUT_MS);
        }
    }
}

static void event_handler(void* arg, esp_event_base_t event_base,
                                int32_t event_id, void* event_data)
{
    (void)arg;
    if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_START) {
        runtime_coordinator_note_progress();
        portENTER_CRITICAL(&s_stats_lock);
        ++s_stats.sta_start_event_count;
        portEXIT_CRITICAL(&s_stats_lock);
        /* wifi_manager_connect() issues the initial request after esp_wifi_start().
         * If STA_START is delivered later, wake the persistent worker instead of
         * issuing a second overlapping esp_wifi_connect(). */
        if ((wifi_event_bits() & WIFI_SHOULD_CONNECT_BIT) != 0 &&
                s_retry_task != NULL) {
            xTaskNotifyGive(s_retry_task);
        }
    } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_STA_DISCONNECTED) {
        runtime_coordinator_note_progress();
        wifi_event_sta_disconnected_t *disconnected = event_data;
        xEventGroupClearBits(s_wifi_events, WIFI_CONNECTED_BIT);
        runtime_coordinator_set(RUNTIME_EVENT_WIFI_GOT_IP, false);
        portENTER_CRITICAL(&s_stats_lock);
        ++s_stats.disconnect_event_count;
        s_stats.connected = false;
        s_stats.ipv4[0] = '\0';
        portEXIT_CRITICAL(&s_stats_lock);
        if ((wifi_event_bits() & WIFI_SHOULD_CONNECT_BIT) == 0) return;
        ESP_LOGW(TAG, "Wi-Fi disconnected (reason=%u); retry remains armed",
                 disconnected == NULL ? 0U : (unsigned)disconnected->reason);
        if (s_retry_task != NULL) {
            xTaskNotifyGive(s_retry_task);
        } else {
            ESP_LOGE(TAG, "Wi-Fi retry worker is unavailable");
        }
    } else if (event_base == IP_EVENT && event_id == IP_EVENT_STA_GOT_IP) {
        runtime_coordinator_note_progress();
        ip_event_got_ip_t* event = (ip_event_got_ip_t*) event_data;
        char ipv4[sizeof(s_stats.ipv4)] = {0};
        if (event != NULL) {
            (void)snprintf(ipv4, sizeof(ipv4), IPSTR,
                           IP2STR(&event->ip_info.ip));
        }
        portENTER_CRITICAL(&s_stats_lock);
        ++s_stats.got_ip_event_count;
        s_stats.connected = true;
        memcpy(s_stats.ipv4, ipv4, sizeof(s_stats.ipv4));
        s_stats.current_connection_attempt = 0;
        portEXIT_CRITICAL(&s_stats_lock);
        reset_retry_delay();
        xEventGroupClearBits(s_wifi_events, WIFI_RETRY_EXHAUSTED_BIT);
        xEventGroupSetBits(s_wifi_events, WIFI_CONNECTED_BIT);
        runtime_coordinator_set(RUNTIME_EVENT_WIFI_FAILED, false);
        runtime_coordinator_set(RUNTIME_EVENT_WIFI_GOT_IP, true);
        ESP_LOGI(TAG, "Got IP address: %s", ipv4);
    } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_AP_START) {
        char ipv4[sizeof(s_stats.ap_ipv4)] = {0};
        esp_netif_ip_info_t info = {0};
        if (s_ap_netif != NULL &&
                esp_netif_get_ip_info(s_ap_netif, &info) == ESP_OK) {
            (void)snprintf(ipv4, sizeof(ipv4), IPSTR, IP2STR(&info.ip));
        }
        portENTER_CRITICAL(&s_stats_lock);
        ++s_stats.ap_start_event_count;
        s_stats.provisioning_ap_active = true;
        memcpy(s_stats.ap_ipv4, ipv4, sizeof(s_stats.ap_ipv4));
        portEXIT_CRITICAL(&s_stats_lock);
        xEventGroupSetBits(s_wifi_events, WIFI_AP_ACTIVE_BIT);
    } else if (event_base == WIFI_EVENT && event_id == WIFI_EVENT_AP_STOP) {
        portENTER_CRITICAL(&s_stats_lock);
        ++s_stats.ap_stop_event_count;
        s_stats.provisioning_ap_active = false;
        s_stats.ap_ipv4[0] = '\0';
        portEXIT_CRITICAL(&s_stats_lock);
        xEventGroupClearBits(s_wifi_events, WIFI_AP_ACTIVE_BIT);
    } else if (event_base == WIFI_EVENT &&
            event_id == WIFI_EVENT_AP_STACONNECTED) {
        portENTER_CRITICAL(&s_stats_lock);
        ++s_stats.ap_station_connect_count;
        portEXIT_CRITICAL(&s_stats_lock);
    } else if (event_base == WIFI_EVENT &&
            event_id == WIFI_EVENT_AP_STADISCONNECTED) {
        portENTER_CRITICAL(&s_stats_lock);
        ++s_stats.ap_station_disconnect_count;
        portEXIT_CRITICAL(&s_stats_lock);
    }
}

static esp_err_t install_secure_ap_placeholder(void)
{
    static const char placeholder_ssid[] = "NodeCam-Initializing";
    static const char hex[] = "0123456789abcdef";
    uint8_t random_bytes[16];
    char password[sizeof(random_bytes) * 2U + 1U];
    esp_fill_random(random_bytes, sizeof(random_bytes));
    for (size_t i = 0; i < sizeof(random_bytes); ++i) {
        password[i * 2U] = hex[random_bytes[i] >> 4];
        password[i * 2U + 1U] = hex[random_bytes[i] & 0x0f];
    }
    password[sizeof(password) - 1U] = '\0';
    wifi_config_t config = {0};
    memcpy(config.ap.ssid, placeholder_ssid, sizeof(placeholder_ssid) - 1U);
    config.ap.ssid_len = sizeof(placeholder_ssid) - 1U;
    memcpy(config.ap.password, password, sizeof(password) - 1U);
    config.ap.channel = 1;
    config.ap.max_connection = 1;
#ifdef CONFIG_ESP_WIFI_SOFTAP_SAE_SUPPORT
    config.ap.authmode = WIFI_AUTH_WPA2_WPA3_PSK;
    config.ap.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;
#else
    config.ap.authmode = WIFI_AUTH_WPA2_PSK;
#endif
    config.ap.pmf_cfg.required = false;
    esp_err_t error = esp_wifi_set_mode(WIFI_MODE_APSTA);
    if (error == ESP_OK) error = esp_wifi_set_config(WIFI_IF_AP, &config);
    if (error == ESP_OK) error = esp_wifi_set_mode(WIFI_MODE_STA);
    memset(password, 0, sizeof(password));
    memset(random_bytes, 0, sizeof(random_bytes));
    memset(&config, 0, sizeof(config));
    return error;
}

bool wifi_manager_init(void)
{
    portENTER_CRITICAL(&s_stats_lock);
    bool already_initialized = s_stats.initialized;
    bool already_attempted = s_init_attempted;
    s_init_attempted = true;
    portEXIT_CRITICAL(&s_stats_lock);
    if (already_initialized) return true;
    if (already_attempted) {
        ESP_LOGE(TAG,
                 "Wi-Fi initialization previously failed; reboot is required before another attempt");
        return false;
    }

    s_wifi_events = xEventGroupCreate();
    if (s_wifi_events == NULL) {
        ESP_LOGE(TAG, "Could not allocate Wi-Fi event group");
        return false;
    }
    if (xTaskCreate(reconnect_task, "wifi_retry", 3072, NULL, 4,
                    &s_retry_task) != pdPASS) {
        ESP_LOGE(TAG, "Could not create persistent Wi-Fi retry worker");
        vEventGroupDelete(s_wifi_events);
        s_wifi_events = NULL;
        return false;
    }

    esp_err_t error = esp_netif_init();
    if (error != ESP_OK && error != ESP_ERR_INVALID_STATE) goto init_failed;
    error = esp_event_loop_create_default();
    if (error != ESP_OK && error != ESP_ERR_INVALID_STATE) goto init_failed;
    s_sta_netif = esp_netif_create_default_wifi_sta();
    s_ap_netif = esp_netif_create_default_wifi_ap();
    if (s_sta_netif == NULL || s_ap_netif == NULL) {
        error = ESP_ERR_NO_MEM;
        goto init_failed;
    }

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    error = esp_wifi_init(&cfg);
    if (error != ESP_OK) goto init_failed;
    /* Application credentials are owned by nvs_config. Keep esp_wifi_set_config
     * candidates and the temporary AP secret in RAM so a failed candidate
     * cannot replace the driver's flash-backed last configuration. */
    error = esp_wifi_set_storage(WIFI_STORAGE_RAM);
    if (error != ESP_OK) goto init_failed;

    esp_event_handler_instance_t instance_any_id;
    esp_event_handler_instance_t instance_got_ip;
    error = esp_event_handler_instance_register(WIFI_EVENT, ESP_EVENT_ANY_ID,
            &event_handler, NULL, &instance_any_id);
    if (error != ESP_OK) goto init_failed;
    error = esp_event_handler_instance_register(IP_EVENT, IP_EVENT_STA_GOT_IP,
            &event_handler, NULL, &instance_got_ip);
    if (error != ESP_OK) goto init_failed;

    error = install_secure_ap_placeholder();
    if (error != ESP_OK) goto init_failed;
    error = esp_wifi_start();
    if (error != ESP_OK) goto init_failed;
    portENTER_CRITICAL(&s_stats_lock);
    s_stats.initialized = true;
    portEXIT_CRITICAL(&s_stats_lock);
    return true;

init_failed:
    ESP_LOGE(TAG, "Wi-Fi initialization failed without stopping local capture: %s",
             esp_err_to_name(error));
    /* An esp_wifi_start() failure can still race a late driver event. Keep the
     * small event group and dormant retry worker alive so a registered handler
     * can never dereference deleted synchronization state. app_main does not
     * retry partial initialization; local capture remains the active service. */
    xEventGroupClearBits(s_wifi_events,
                         WIFI_SHOULD_CONNECT_BIT | WIFI_CONNECTED_BIT);
    return false;
}

static bool connect_with_policy(const char *ssid, const char *password,
                                uint32_t attempt_limit)
{
    if (s_wifi_events == NULL) {
        ESP_LOGE(TAG, "Wi-Fi manager is not initialized");
        return false;
    }
    if (ssid == NULL || password == NULL) {
        ESP_LOGE(TAG, "SSID is empty. Cannot connect.");
        return false;
    }
    size_t ssid_length = strnlen(ssid, sizeof(s_ssid));
    size_t password_length = strnlen(password, sizeof(s_pass));
    if (ssid_length == 0 || ssid_length >= sizeof(s_ssid) ||
            password_length < 8 || password_length > 63) {
        ESP_LOGE(TAG, "Invalid Wi-Fi credential lengths");
        return false;
    }
    memcpy(s_ssid, ssid, ssid_length + 1);
    memcpy(s_pass, password, password_length + 1);

    xEventGroupClearBits(s_wifi_events,
                         WIFI_SHOULD_CONNECT_BIT | WIFI_CONNECTED_BIT |
                         WIFI_RETRY_EXHAUSTED_BIT);
    portENTER_CRITICAL(&s_stats_lock);
    bool was_connected = s_stats.connected;
    s_stats.should_connect = false;
    s_stats.connected = false;
    s_stats.ipv4[0] = '\0';
    s_stats.current_connection_attempt = 0;
    s_stats.connection_attempt_limit = attempt_limit;
    portEXIT_CRITICAL(&s_stats_lock);
    if (was_connected) {
        esp_err_t disconnect_error = esp_wifi_disconnect();
        if (disconnect_error != ESP_OK &&
                disconnect_error != ESP_ERR_WIFI_NOT_CONNECT) {
            ESP_LOGW(TAG, "Pre-configuration disconnect failed: %s",
                     esp_err_to_name(disconnect_error));
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }

    wifi_config_t wifi_config = {
        .sta = {
            .scan_method = WIFI_ALL_CHANNEL_SCAN,
            .threshold.authmode = WIFI_AUTH_WPA2_PSK,
            .pmf_cfg = {
                .capable = true,
                .required = false
            },
            .sae_pwe_h2e = WPA3_SAE_PWE_BOTH,
            .failure_retry_cnt = 0,
        },
    };
    memcpy(wifi_config.sta.ssid, s_ssid, ssid_length);
    memcpy(wifi_config.sta.password, s_pass, password_length);

    wifi_mode_t mode = (wifi_event_bits() & WIFI_AP_ACTIVE_BIT) != 0 ?
            WIFI_MODE_APSTA : WIFI_MODE_STA;
    esp_err_t error = esp_wifi_set_mode(mode);
    if (error == ESP_OK) {
        error = esp_wifi_set_config(WIFI_IF_STA, &wifi_config);
    }
    memset(&wifi_config, 0, sizeof(wifi_config));
    if (error != ESP_OK) {
        ESP_LOGE(TAG, "Wi-Fi station configuration failed: %s",
                 esp_err_to_name(error));
        return false;
    }
    ESP_LOGI(TAG, "Connecting with provisioned Wi-Fi credentials (ssid_bytes=%u)",
             (unsigned)ssid_length);
    reset_retry_delay();
    xEventGroupSetBits(s_wifi_events, WIFI_SHOULD_CONNECT_BIT);
    portENTER_CRITICAL(&s_stats_lock);
    s_stats.should_connect = true;
    portEXIT_CRITICAL(&s_stats_lock);
    error = request_connection(false);
    if (error != ESP_OK && s_retry_task != NULL) xTaskNotifyGive(s_retry_task);
    return error == ESP_OK;
}

bool wifi_manager_connect(const char *ssid, const char *password)
{
    return connect_with_policy(ssid, password, 0);
}

bool wifi_manager_connect_bounded(const char *ssid, const char *password,
                                  uint32_t attempt_limit)
{
    if (attempt_limit == 0 || attempt_limit > 20) {
        ESP_LOGE(TAG, "Invalid bounded Wi-Fi attempt limit");
        return false;
    }
    return connect_with_policy(ssid, password, attempt_limit);
}

void wifi_manager_disconnect(void)
{
    if (s_wifi_events == NULL) return;
    xEventGroupClearBits(s_wifi_events,
                         WIFI_SHOULD_CONNECT_BIT | WIFI_CONNECTED_BIT |
                         WIFI_RETRY_EXHAUSTED_BIT);
    portENTER_CRITICAL(&s_stats_lock);
    s_stats.should_connect = false;
    s_stats.connected = false;
    s_stats.ipv4[0] = '\0';
    s_stats.current_connection_attempt = 0;
    portEXIT_CRITICAL(&s_stats_lock);
    memset(s_ssid, 0, sizeof(s_ssid));
    memset(s_pass, 0, sizeof(s_pass));
    esp_err_t error = esp_wifi_disconnect();
    if (error != ESP_OK && error != ESP_ERR_WIFI_NOT_CONNECT) {
        ESP_LOGW(TAG, "Wi-Fi disconnect request failed: %s",
                 esp_err_to_name(error));
    }
}

bool wifi_manager_is_connected(void)
{
    return (wifi_event_bits() & WIFI_CONNECTED_BIT) != 0;
}

bool wifi_manager_wait_for_connection(uint32_t timeout_ms)
{
    if (s_wifi_events == NULL) return false;
    EventBits_t bits = xEventGroupWaitBits(s_wifi_events, WIFI_CONNECTED_BIT,
            pdFALSE, pdFALSE, pdMS_TO_TICKS(timeout_ms));
    return (bits & WIFI_CONNECTED_BIT) != 0;
}

wifi_connection_outcome_t wifi_manager_wait_for_connection_outcome(
        uint32_t timeout_ms)
{
    if (s_wifi_events == NULL) return WIFI_CONNECTION_OUTCOME_TIMEOUT;
    EventBits_t bits = xEventGroupWaitBits(s_wifi_events,
            WIFI_CONNECTED_BIT | WIFI_RETRY_EXHAUSTED_BIT,
            pdFALSE, pdFALSE, pdMS_TO_TICKS(timeout_ms));
    if ((bits & WIFI_CONNECTED_BIT) != 0)
        return WIFI_CONNECTION_OUTCOME_CONNECTED;
    if ((bits & WIFI_RETRY_EXHAUSTED_BIT) != 0)
        return WIFI_CONNECTION_OUTCOME_EXHAUSTED;
    return WIFI_CONNECTION_OUTCOME_TIMEOUT;
}

bool wifi_manager_wait_for_retry_exhausted(uint32_t timeout_ms)
{
    if (s_wifi_events == NULL) return false;
    EventBits_t bits = xEventGroupWaitBits(s_wifi_events,
            WIFI_RETRY_EXHAUSTED_BIT, pdFALSE, pdFALSE,
            pdMS_TO_TICKS(timeout_ms));
    return (bits & WIFI_RETRY_EXHAUSTED_BIT) != 0;
}

void wifi_manager_ack_retry_exhausted(void)
{
    if (s_wifi_events != NULL)
        xEventGroupClearBits(s_wifi_events, WIFI_RETRY_EXHAUSTED_BIT);
}

bool wifi_manager_get_ipv4(char *output, size_t capacity)
{
    if (output == NULL || capacity < sizeof(s_stats.ipv4)) return false;
    portENTER_CRITICAL(&s_stats_lock);
    memcpy(output, s_stats.ipv4, sizeof(s_stats.ipv4));
    bool valid = s_stats.connected && s_stats.ipv4[0] != '\0';
    portEXIT_CRITICAL(&s_stats_lock);
    if (!valid) output[0] = '\0';
    return valid;
}

bool wifi_manager_get_ap_ipv4(char *output, size_t capacity)
{
    if (output == NULL || capacity < sizeof(s_stats.ap_ipv4)) return false;
    portENTER_CRITICAL(&s_stats_lock);
    memcpy(output, s_stats.ap_ipv4, sizeof(s_stats.ap_ipv4));
    bool valid = s_stats.provisioning_ap_active && output[0] != '\0';
    portEXIT_CRITICAL(&s_stats_lock);
    if (!valid) output[0] = '\0';
    return valid;
}

bool wifi_manager_start_provisioning_ap(const char *ssid, const char *password,
                                        char *ipv4, size_t ipv4_capacity)
{
    if (s_wifi_events == NULL || ssid == NULL || password == NULL) return false;
    size_t ssid_length = strnlen(ssid, WIFI_SSID_MAX_BYTES + 1U);
    size_t password_length = strnlen(password, WIFI_PASSWORD_MAX_BYTES + 2U);
    if (ssid_length == 0 || ssid_length > WIFI_SSID_MAX_BYTES ||
            password_length < WIFI_PASSWORD_MIN_BYTES ||
            password_length > WIFI_PASSWORD_MAX_BYTES) return false;

    wifi_config_t config = {0};
    memcpy(config.ap.ssid, ssid, ssid_length);
    config.ap.ssid_len = (uint8_t)ssid_length;
    memcpy(config.ap.password, password, password_length);
    config.ap.channel = 1;
    config.ap.max_connection = 2;
    config.ap.ssid_hidden = 0;
#ifdef CONFIG_ESP_WIFI_SOFTAP_SAE_SUPPORT
    config.ap.authmode = WIFI_AUTH_WPA2_WPA3_PSK;
    config.ap.sae_pwe_h2e = WPA3_SAE_PWE_BOTH;
#else
    config.ap.authmode = WIFI_AUTH_WPA2_PSK;
#endif
    config.ap.pmf_cfg.required = false;

    esp_err_t error = esp_wifi_set_mode(WIFI_MODE_APSTA);
    if (error == ESP_OK) error = esp_wifi_set_config(WIFI_IF_AP, &config);
    memset(&config, 0, sizeof(config));
    if (error != ESP_OK) {
        ESP_LOGE(TAG, "Secure provisioning AP configuration failed: %s",
                 esp_err_to_name(error));
        return false;
    }
    EventBits_t bits = xEventGroupWaitBits(s_wifi_events, WIFI_AP_ACTIVE_BIT,
            pdFALSE, pdFALSE, pdMS_TO_TICKS(3000));
    if ((bits & WIFI_AP_ACTIVE_BIT) == 0) {
        ESP_LOGE(TAG, "Provisioning AP did not report start within 3000 ms");
        return false;
    }
    if (ipv4 != NULL && ipv4_capacity > 0) {
        if (!wifi_manager_get_ap_ipv4(ipv4, ipv4_capacity)) return false;
    }
    return true;
}

bool wifi_manager_stop_provisioning_ap(void)
{
    if (s_wifi_events == NULL) return false;
    if ((wifi_event_bits() & WIFI_AP_ACTIVE_BIT) == 0) return true;
    esp_err_t error = esp_wifi_set_mode(WIFI_MODE_STA);
    if (error != ESP_OK) {
        ESP_LOGE(TAG, "Provisioning AP stop failed: %s", esp_err_to_name(error));
        return false;
    }
    TickType_t started = xTaskGetTickCount();
    TickType_t timeout = pdMS_TO_TICKS(1000);
    while ((wifi_event_bits() & WIFI_AP_ACTIVE_BIT) != 0 &&
            xTaskGetTickCount() - started < timeout) {
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    return (wifi_event_bits() & WIFI_AP_ACTIVE_BIT) == 0;
}

bool wifi_manager_scan(wifi_manager_scan_result_t *results, uint16_t *count)
{
    if (results == NULL || count == NULL || *count == 0 ||
            *count > WIFI_MANAGER_MAX_SCAN_RESULTS) return false;
    uint16_t capacity = *count;
    wifi_scan_config_t scan = {
        .show_hidden = false,
        .scan_type = WIFI_SCAN_TYPE_ACTIVE,
        .scan_time.active = {.min = 30, .max = 120},
    };
    esp_err_t error = esp_wifi_scan_start(&scan, true);
    if (error != ESP_OK) return false;

    wifi_ap_record_t *records = calloc(capacity, sizeof(*records));
    if (records == NULL) {
        (void)esp_wifi_clear_ap_list();
        return false;
    }
    uint16_t found = capacity;
    error = esp_wifi_scan_get_ap_records(&found, records);
    if (error != ESP_OK) {
        free(records);
        (void)esp_wifi_clear_ap_list();
        return false;
    }
    uint16_t written = 0;
    for (uint16_t i = 0; i < found && written < capacity; ++i) {
        size_t length = strnlen((const char *)records[i].ssid,
                                WIFI_SSID_MAX_BYTES + 1U);
        if (length == 0 || length > WIFI_SSID_MAX_BYTES) continue;
        bool duplicate = false;
        for (uint16_t j = 0; j < written; ++j) {
            if (strcmp(results[j].ssid, (const char *)records[i].ssid) == 0) {
                duplicate = true;
                if (records[i].rssi > results[j].rssi)
                    results[j].rssi = records[i].rssi;
                break;
            }
        }
        if (duplicate) continue;
        memcpy(results[written].ssid, records[i].ssid, length);
        results[written].ssid[length] = '\0';
        results[written].rssi = records[i].rssi;
        results[written].auth_mode = (uint8_t)records[i].authmode;
        ++written;
    }
    free(records);
    *count = written;
    return true;
}

void wifi_manager_get_stats(wifi_manager_stats_t *stats)
{
    if (stats == NULL) return;
    portENTER_CRITICAL(&s_stats_lock);
    *stats = s_stats;
    portEXIT_CRITICAL(&s_stats_lock);
}
