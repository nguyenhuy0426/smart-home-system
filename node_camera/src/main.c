#include "ble_mesh_handler.h"
#include "camera_capture.h"
#include "camera_runtime.h"
#include "camera_server.h"
#include "nvs_config.h"
#include "resource_monitor.h"
#include "runtime_coordinator.h"
#include "storage_sd.h"
#include "wifi_manager.h"
#include "wifi_provisioning.h"

#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include <stdbool.h>
#include <string.h>

#define TAG "NODE_CAMERA_MAIN"
#define FIRST_IP_WAIT_WINDOW_MS 10000U
#define SERVER_RETRY_MIN_MS 1000U
#define SERVER_RETRY_MAX_MS 30000U
#define STORED_WIFI_ATTEMPT_LIMIT 5U
#define BLE_READY_WAIT_ATTEMPTS 120U
#define BLE_READY_POLL_MS 25U

#ifndef NODE_CAMERA_EXPERIMENT_PROFILE
#define NODE_CAMERA_EXPERIMENT_PROFILE 0
#endif

enum {
    STARTUP_PROFILE_NORMAL = 0,
    STARTUP_PROFILE_CAMERA_ONLY = 1,
    STARTUP_PROFILE_CAMERA_BLE = 2,
    STARTUP_PROFILE_CAMERA_WIFI = 3,
    STARTUP_PROFILE_CAMERA_BLE_WIFI = 4,
    STARTUP_PROFILE_CAMERA_WIFI_BLE = 5,
    STARTUP_PROFILE_CAMERA_BLE_STOP_WIFI = 6,
    STARTUP_PROFILE_CAMERA_BLE_RELEASE_WIFI = 7,
};

static app_config_t s_config;
static TaskHandle_t s_network_supervisor;
static TaskHandle_t s_ip_waiter;
static sd_sink_policy_t s_sd_policy;
static web_upload_policy_t s_web_policy;
static bool s_storage_policy_loaded;
static bool s_storage_started;
static bool s_diagnostics_started;

static bool start_network_supervisor(void);
static bool start_ip_waiter(void);
static bool start_wifi_driver_measured(const char *stage);
static void provisioning_connected(void *context);

static void start_storage_measured(void)
{
    if (s_storage_started) return;
    s_storage_started = true;
    resource_monitor_log_startup_snapshot("before_optional_sd_start");
    if (!s_storage_policy_loaded) {
        ESP_LOGE(TAG,
                 "Optional storage policy read/validation failed; SD and web-upload sinks remain disabled");
        resource_monitor_log_startup_snapshot("optional_sd_policy_rejected");
        return;
    }
    if (!storage_sd_start(&s_sd_policy)) {
        ESP_LOGE(TAG,
                 "SD recording setup did not become ready; local capture and other runtime services continue");
    }
    if (s_web_policy.enabled) {
        ESP_LOGW(TAG,
                 "Web-upload policy is configured but no authorized API contract is installed; upload sink remains fail-closed");
    }
    resource_monitor_log_startup_snapshot("optional_sd_start_complete");
}

static void start_diagnostics_measured(void)
{
    if (s_diagnostics_started) return;
    s_diagnostics_started = true;
    resource_monitor_log_startup_snapshot("before_optional_resource_monitor");
    bool started = resource_monitor_start();
    resource_monitor_log_startup_snapshot(started ?
            "optional_resource_monitor_started" :
            "optional_resource_monitor_failed");
}

static bool transition_from_ble_to_wifi(void *context)
{
    (void)context;
    app_config_t verified;
    wifi_credentials_t credentials;
    if (!nvs_config_load(&verified) ||
            !nvs_config_load_wifi_credentials(&credentials)) {
        memset(&verified, 0, sizeof(verified));
        memset(&credentials, 0, sizeof(credentials));
        ESP_LOGE(TAG,
                 "Committed provisioning record failed read-back validation; BLE remains active until safe reboot");
        return false;
    }

    if (!runtime_coordinator_transition(
            RUNTIME_STATE_CONFIGURATION_COMMITTED)) {
        memset(&verified, 0, sizeof(verified));
        memset(&credentials, 0, sizeof(credentials));
        return false;
    }

    resource_monitor_log_startup_snapshot("production_before_ble_shutdown");
    if (!runtime_coordinator_transition(RUNTIME_STATE_BLE_SHUTDOWN)) {
        memset(&verified, 0, sizeof(verified));
        memset(&credentials, 0, sizeof(credentials));
        return false;
    }
    runtime_coordinator_set(RUNTIME_EVENT_BLE_STOPPING, true);
    bool stopped = ble_mesh_handler_shutdown(true);
    runtime_coordinator_set(RUNTIME_EVENT_BLE_STOPPING, false);
    if (!stopped) {
        memset(&verified, 0, sizeof(verified));
        memset(&credentials, 0, sizeof(credentials));
        return false;
    }
    runtime_coordinator_set(RUNTIME_EVENT_BLE_READY, false);
    resource_monitor_log_startup_snapshot("production_ble_released");

    s_config = verified;
    memset(&verified, 0, sizeof(verified));
    camera_runtime_update_config_state(true,
            s_config.gateway_ip[0] != '\0' && s_config.gateway_port != 0);
    bool wifi_started = start_wifi_driver_measured("production_before_wifi_init");
    if (!wifi_started) {
        memset(&credentials, 0, sizeof(credentials));
        return false;
    }
    if (!wifi_provisioning_init(provisioning_connected, NULL)) {
        ESP_LOGE(TAG, "Wi-Fi provisioning controller failed after BLE release");
        memset(&credentials, 0, sizeof(credentials));
        return false;
    }
    if (!wifi_manager_connect_bounded(credentials.ssid, credentials.password,
            STORED_WIFI_ATTEMPT_LIMIT)) {
        ESP_LOGW(TAG,
                 "Initial post-BLE Wi-Fi request failed; the single bounded retry owner remains armed");
    }
    memset(&credentials, 0, sizeof(credentials));
    (void)start_ip_waiter();
    resource_monitor_log_startup_snapshot(
            "production_ble_to_wifi_transition_complete");
    ESP_LOGI(TAG,
             "Production transition complete: local camera active, BLE memory released, Wi-Fi retry owner active");
    return true;
}

static bool start_ble_measured(const char *stage)
{
    if (!runtime_coordinator_transition(RUNTIME_STATE_BLE_BOOTSTRAP))
        return false;
    resource_monitor_log_startup_snapshot(stage);
    runtime_coordinator_set(RUNTIME_EVENT_BLE_STARTING, true);
    bool initialized = ble_mesh_handler_init();
    bool ready = false;
    for (uint32_t attempt = 0U;
            initialized && attempt < BLE_READY_WAIT_ATTEMPTS; ++attempt) {
        if (ble_mesh_handler_is_ready()) {
            ready = true;
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(BLE_READY_POLL_MS));
    }
    runtime_coordinator_set(RUNTIME_EVENT_BLE_STARTING, false);
    runtime_coordinator_set(RUNTIME_EVENT_BLE_READY, ready);
    if (!ready) {
        ESP_LOGE(TAG,
                 "BLE Mesh did not report real readiness within bounded %u ms",
                 (unsigned)(BLE_READY_WAIT_ATTEMPTS * BLE_READY_POLL_MS));
        if (initialized) {
            runtime_coordinator_set(RUNTIME_EVENT_BLE_STOPPING, true);
            bool cleaned = ble_mesh_handler_shutdown(false);
            runtime_coordinator_set(RUNTIME_EVENT_BLE_STOPPING, false);
            ESP_LOGW(TAG, "BLE readiness failure cleanup=%s",
                     cleaned ? "complete" : "incomplete");
        }
        (void)runtime_coordinator_transition(RUNTIME_STATE_DEGRADED);
    }
    resource_monitor_log_startup_snapshot(ready ?
            "ble_init_success" : "ble_init_failed");
    return ready;
}

static bool start_wifi_driver_measured(const char *stage)
{
    if (!runtime_coordinator_transition(RUNTIME_STATE_WIFI_STARTING))
        return false;
    resource_monitor_log_startup_snapshot(stage);
    runtime_coordinator_set(RUNTIME_EVENT_WIFI_STARTING, true);
    bool ready = wifi_manager_init();
    runtime_coordinator_set(RUNTIME_EVENT_WIFI_STARTING, false);
    runtime_coordinator_set(RUNTIME_EVENT_WIFI_FAILED, !ready);
    (void)runtime_coordinator_transition(ready ? RUNTIME_STATE_WIFI_WAIT_IP :
            RUNTIME_STATE_DEGRADED);
    resource_monitor_log_startup_snapshot(ready ?
            "wifi_init_success" : "wifi_init_failed");
    return ready;
}

static bool run_experiment_profile(void)
{
    if (NODE_CAMERA_EXPERIMENT_PROFILE == STARTUP_PROFILE_NORMAL) return false;
    ESP_LOGW(TAG,
             "DIAGNOSTIC STARTUP PROFILE=%d active; credentials, portal, servers and NVS writes are disabled",
             NODE_CAMERA_EXPERIMENT_PROFILE);
    switch (NODE_CAMERA_EXPERIMENT_PROFILE) {
    case STARTUP_PROFILE_CAMERA_ONLY:
        resource_monitor_log_startup_snapshot("experiment_camera_only_ready");
        break;
    case STARTUP_PROFILE_CAMERA_BLE:
        (void)start_ble_measured("before_ble_init");
        break;
    case STARTUP_PROFILE_CAMERA_WIFI:
        (void)start_wifi_driver_measured("before_wifi_init");
        break;
    case STARTUP_PROFILE_CAMERA_BLE_WIFI:
        (void)start_ble_measured("before_ble_init");
        vTaskDelay(pdMS_TO_TICKS(1000));
        (void)start_wifi_driver_measured("before_wifi_init_after_ble");
        break;
    case STARTUP_PROFILE_CAMERA_WIFI_BLE:
        (void)start_wifi_driver_measured("before_wifi_init");
        vTaskDelay(pdMS_TO_TICKS(1000));
        (void)start_ble_measured("before_ble_init_after_wifi");
        break;
    case STARTUP_PROFILE_CAMERA_BLE_STOP_WIFI:
    case STARTUP_PROFILE_CAMERA_BLE_RELEASE_WIFI: {
        bool release_memory = NODE_CAMERA_EXPERIMENT_PROFILE ==
                STARTUP_PROFILE_CAMERA_BLE_RELEASE_WIFI;
        if (start_ble_measured("before_ble_init")) {
            vTaskDelay(pdMS_TO_TICKS(1000));
            resource_monitor_log_startup_snapshot("before_ble_shutdown");
            runtime_coordinator_set(RUNTIME_EVENT_BLE_STOPPING, true);
            bool stopped = ble_mesh_handler_shutdown(release_memory);
            runtime_coordinator_set(RUNTIME_EVENT_BLE_STOPPING, false);
            if (stopped) runtime_coordinator_set(RUNTIME_EVENT_BLE_READY, false);
            resource_monitor_log_startup_snapshot(stopped ?
                    "ble_shutdown_success" : "ble_shutdown_failed");
            if (stopped) {
                vTaskDelay(pdMS_TO_TICKS(1000));
                (void)start_wifi_driver_measured(
                        "before_wifi_init_after_ble_shutdown");
            }
        }
        break;
    }
    default:
        ESP_LOGE(TAG, "Unknown diagnostic startup profile=%d; camera-only safety fallback selected",
                 NODE_CAMERA_EXPERIMENT_PROFILE);
        break;
    }
    resource_monitor_log_startup_snapshot("experiment_profile_complete");
    (void)resource_monitor_start();
    return true;
}

static void network_supervisor_task(void *context)
{
    (void)context;
    uint32_t server_retry_ms = SERVER_RETRY_MIN_MS;
    while (!camera_server_is_started()) {
        if (!wifi_manager_wait_for_connection(FIRST_IP_WAIT_WINDOW_MS)) {
            wifi_manager_stats_t wifi_stats;
            wifi_manager_get_stats(&wifi_stats);
            ESP_LOGW(TAG,
                     "Network service supervisor lost IP during startup duration_ms=%u attempts=%u disconnects=%u retries=%u local_capture=continues",
                     (unsigned)FIRST_IP_WAIT_WINDOW_MS,
                     (unsigned)wifi_stats.connect_attempt_count,
                     (unsigned)wifi_stats.disconnect_event_count,
                     (unsigned)wifi_stats.retry_attempt_count);
            continue;
        }

        char ipv4[16] = {0};
        (void)wifi_manager_get_ipv4(ipv4, sizeof(ipv4));
        ESP_LOGI(TAG, "Real Got-IP observed at %s; starting authenticated camera services",
                 ipv4);
        runtime_coordinator_set(RUNTIME_EVENT_WIFI_GOT_IP, true);
        resource_monitor_log_startup_snapshot("got_ip_before_required_services");
        if (camera_server_start(&s_config)) {
            runtime_coordinator_set(RUNTIME_EVENT_RTSP_READY, true);
            (void)runtime_coordinator_transition(RUNTIME_STATE_NETWORK_READY);
            resource_monitor_log_startup_snapshot(
                    "required_http_rtsp_services_ready");
            start_storage_measured();
            start_diagnostics_measured();
            break;
        }

        ESP_LOGE(TAG,
                 "Camera service start attempt failed; retrying in %u ms while local capture continues",
                 (unsigned)server_retry_ms);
        vTaskDelay(pdMS_TO_TICKS(server_retry_ms));
        server_retry_ms = server_retry_ms >= SERVER_RETRY_MAX_MS / 2U ?
                SERVER_RETRY_MAX_MS : server_retry_ms * 2U;
    }
    ESP_LOGI(TAG, "Network supervisor confirmed bounded server readiness");
    s_network_supervisor = NULL;
    vTaskDelete(NULL);
}

static void ip_waiter_task(void *context)
{
    (void)context;
    uint32_t wait_window = 0U;
    while (!wifi_manager_wait_for_connection(FIRST_IP_WAIT_WINDOW_MS)) {
        ++wait_window;
        wifi_manager_stats_t wifi_stats;
        wifi_manager_get_stats(&wifi_stats);
        ESP_LOGW(TAG,
                 "Bounded Got-IP wait expired window=%u duration_ms=%u attempts=%u disconnects=%u retries=%u local_capture=continues",
                 (unsigned)wait_window, (unsigned)FIRST_IP_WAIT_WINDOW_MS,
                 (unsigned)wifi_stats.connect_attempt_count,
                 (unsigned)wifi_stats.disconnect_event_count,
                 (unsigned)wifi_stats.retry_attempt_count);
    }
    resource_monitor_log_startup_snapshot("real_got_ip_before_network_supervisor");
    if (!start_network_supervisor()) {
        ESP_LOGE(TAG,
                 "Could not create required camera network supervisor after Got-IP; SD and diagnostics will not start");
        (void)runtime_coordinator_transition(RUNTIME_STATE_DEGRADED);
    }
    s_ip_waiter = NULL;
    vTaskDelete(NULL);
}

static bool start_ip_waiter(void)
{
    if (wifi_manager_is_connected()) return start_network_supervisor();
    if (s_ip_waiter != NULL) return true;
    if (xTaskCreate(ip_waiter_task, "camera_ip_waiter", 3072, NULL, 4,
            &s_ip_waiter) != pdPASS) {
        s_ip_waiter = NULL;
        ESP_LOGE(TAG, "Could not create bounded Got-IP waiter");
        return false;
    }
    return true;
}

static bool start_network_supervisor(void)
{
    if (camera_server_is_started() || s_network_supervisor != NULL) return true;
    if (xTaskCreate(network_supervisor_task, "camera_net_supervisor",
            4096, NULL, 5, &s_network_supervisor) != pdPASS) {
        s_network_supervisor = NULL;
        ESP_LOGE(TAG,
                 "Could not create camera network supervisor; local capture continues");
        return false;
    }
    return true;
}

static void provisioning_connected(void *context)
{
    (void)context;
    app_config_t verified;
    if (!nvs_config_load(&verified)) {
        ESP_LOGW(TAG,
                 "Wi-Fi reached Got-IP and was stored, but the complete non-Wi-Fi provisioning record is still unavailable; rebooting into preserved BLE bootstrap mode");
        camera_runtime_update_config_state(false, false);
        vTaskDelay(pdMS_TO_TICKS(1500));
        esp_restart();
        return;
    }
    s_config = verified;
    camera_runtime_update_config_state(true,
            s_config.gateway_ip[0] != '\0' && s_config.gateway_port != 0);
    ESP_LOGI(TAG,
             "Wi-Fi-only NVS update preserved and revalidated the complete node configuration");
    (void)start_network_supervisor();
}

void app_main(void)
{
    ESP_LOGI(TAG, "Initializing local-first camera node");
    (void)runtime_coordinator_init();
    resource_monitor_log_startup_snapshot("boot_entry");
    bool nvs_ready = nvs_config_init();
    if (!nvs_ready) {
        ESP_LOGE(TAG, "NVS initialization failed; provisioning and network "
                "services disabled, local capture continues");
    }
    int local_commit_requested = 0;
    bool force_ble_reconfiguration = nvs_ready &&
            nvs_config_consume_ble_boot_request(&local_commit_requested);
    bool provisioned = nvs_ready && nvs_config_load(&s_config);
    if (!provisioned) memset(&s_config, 0, sizeof(s_config));
    wifi_credentials_t wifi_credentials;
    bool have_wifi_credentials = nvs_ready &&
            nvs_config_load_wifi_credentials(&wifi_credentials);
    char auth_material[sizeof(s_config.auth_key)];
    bool have_auth_material = nvs_ready &&
            nvs_config_load_auth_key(auth_material, sizeof(auth_material));
    memset(auth_material, 0, sizeof(auth_material));
    bool use_secure_wifi_recovery = !provisioned &&
            !have_wifi_credentials && have_auth_material;

    /* Local core: bring up the physical camera first, independent of
     * provisioning, Wi-Fi, and the gateway. A camera failure is reported and
     * must not block provisioning or network bring-up; camera_server_start()
     * itself refuses to expose endpoints while capture is not ready. No
     * frames are ever fabricated. */
    bool camera_initialized = camera_capture_init();
    resource_monitor_log_startup_snapshot("camera_init_complete");
    if (!camera_initialized) {
        ESP_LOGE(TAG, "Camera hardware initialization failed; local capture unavailable");
    }

    camera_runtime_state_t runtime_state = {
        .nvs_ready = nvs_ready,
        .config_provisioned = provisioned,
        .gateway_configured = provisioned && s_config.gateway_ip[0] != '\0' &&
                s_config.gateway_port != 0,
    };
    if (!camera_runtime_start(&runtime_state)) {
        ESP_LOGE(TAG,
                 "Could not start continuous local camera runtime; initial capture diagnostics were still attempted");
    }
    resource_monitor_log_startup_snapshot("camera_runtime_started");

    s_storage_policy_loaded = nvs_ready && nvs_config_load_storage_policies(
            &s_sd_policy, &s_web_policy);

    if (run_experiment_profile()) {
        memset(&wifi_credentials, 0, sizeof(wifi_credentials));
        return;
    }

    /* The classic ESP32 cannot sustain camera + full BLE Mesh + Wi-Fi driver
     * in the measured internal heap. Preserve both provisioning paths as
     * mutually exclusive modes: BLE bootstraps missing auth/non-Wi-Fi fields;
     * a device that already has auth material but lacks STA fields can use the
     * secured local portal. A complete device uses STA and can explicitly
     * reopen that portal through its authenticated camera HTTP server. */
    if (nvs_ready && (force_ble_reconfiguration ||
            (!provisioned && !use_secure_wifi_recovery))) {
        ESP_LOGW(TAG,
                 "BLE-exclusive boot mode=%s secure_ap_material_available=%d local_capture=continues",
                 force_ble_reconfiguration ? "one_shot_reconfiguration" :
                         "initial_bootstrap",
                 have_auth_material);
        ble_mesh_handler_set_transition_callback(
                transition_from_ble_to_wifi, NULL);
        bool ble_started = start_ble_measured("before_ble_init");
        if (!ble_started) {
            ESP_LOGE(TAG,
                     "BLE Mesh provisioning initialization failed; local capture continues independently");
            if (force_ble_reconfiguration) {
                ESP_LOGE(TAG,
                         "One-shot BLE reconfiguration failed; bounded reboot will select normal station mode without looping");
                vTaskDelay(pdMS_TO_TICKS(500));
                esp_restart();
            }
        }
        if (force_ble_reconfiguration && local_commit_requested) {
            ESP_LOGI(TAG,
                     "Authorized one-shot local commit consumed after the BLE readiness gate");
            if (!ble_started ||
                    !ble_mesh_handler_request_committed_transition()) {
                ESP_LOGE(TAG,
                         "Local committed transition could not be queued; bounded reboot selects exclusive Wi-Fi mode");
                vTaskDelay(pdMS_TO_TICKS(500));
                esp_restart();
            }
        }
    }

    if (!force_ble_reconfiguration && nvs_ready &&
            (provisioned || use_secure_wifi_recovery)) {
        ESP_LOGI(TAG,
                 "Provisioning network mode=%s secure_ap_material_available=%d ble_concurrent=0",
                 provisioned ? "station" : "secure_local_portal",
                 have_auth_material);
        resource_monitor_log_startup_snapshot(
                "normal_boot_before_btdm_release");
        bool bluetooth_released = ble_mesh_handler_release_unused_memory();
        resource_monitor_log_startup_snapshot(bluetooth_released ?
                "normal_boot_btdm_release_success" :
                "normal_boot_btdm_release_failed");
        bool wifi_started = bluetooth_released &&
                start_wifi_driver_measured("before_wifi_init");
        if (!wifi_started) {
            ESP_LOGE(TAG,
                     "Required BTDM release or Wi-Fi initialization failed; network services disabled, local capture continues");
            (void)runtime_coordinator_transition(RUNTIME_STATE_DEGRADED);
        } else {
            if (!wifi_provisioning_init(provisioning_connected, NULL)) {
                ESP_LOGE(TAG,
                         "Secure local Wi-Fi provisioning controller failed to initialize");
            }
            if (provisioned && have_wifi_credentials) {
                if (!wifi_manager_connect_bounded(wifi_credentials.ssid,
                        wifi_credentials.password,
                        STORED_WIFI_ATTEMPT_LIMIT)) {
                    ESP_LOGW(TAG,
                         "Initial Wi-Fi connect request failed; bounded retry worker remains responsible");
                }
                memset(&wifi_credentials, 0, sizeof(wifi_credentials));
                if (provisioned) (void)start_ip_waiter();
            } else if (use_secure_wifi_recovery) {
                memset(&wifi_credentials, 0, sizeof(wifi_credentials));
                if (!wifi_provisioning_activate(
                        WIFI_PROVISIONING_REASON_NO_CREDENTIALS)) {
                    ESP_LOGW(TAG,
                             "No valid STA credentials and secure AP activation was unavailable; BLE provisioning remains the recovery path");
                }
            }
        }
    }
    memset(&wifi_credentials, 0, sizeof(wifi_credentials));
    resource_monitor_log_startup_snapshot("app_main_complete");
}
