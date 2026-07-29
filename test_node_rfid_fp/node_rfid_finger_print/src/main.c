#include "access_authorization.h"
#include "access_control_pipeline.h"
#include "ble_mesh_handler.h"
#include "board_pins.h"
#include "credential_store.h"
#include "display_ssd1306.h"
#include "fingerprint_button.h"
#include "fingerprint_maintenance.h"
#include "ingest_auth.h"
#include "mfrc522.h"
#include "nvs_config.h"
#include "relay.h"
#include "rfid_session.h"
#include "tzm1026.h"
#include "wifi_manager.h"

#include "driver/gpio.h"
#include "esp_http_client.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#define TAG "ACCESS_NODE"

#define STATE_RFID_READY BIT0
#define STATE_FINGERPRINT_READY BIT1
#define STATE_BLE_READY BIT2
#define STATE_FP_MAINTENANCE_ACTIVE BIT3

#define CREDENTIAL_QUEUE_LENGTH 8
#define RFID_DECISION_QUEUE_LENGTH 4
#define GATEWAY_QUEUE_LENGTH 4
#define FP_UI_QUEUE_LENGTH 1
#define LOCAL_TASK_CORE 1
#define NETWORK_TASK_CORE tskNO_AFFINITY

#define RELAY_TASK_PRIORITY 7
#define ACCESS_TASK_PRIORITY 6
#define READER_TASK_PRIORITY 5
#define GATEWAY_TASK_PRIORITY 3
#define NETWORK_TASK_PRIORITY 2

#define PERIPHERAL_RETRY_INITIAL_MS 1000U
#define PERIPHERAL_RETRY_MAX_MS 30000U
#define CREDENTIAL_BOOTSTRAP_ARM_WINDOW_MS 30000U
#define CREDENTIAL_BOOTSTRAP_HOLD_MS 8000U
#define CREDENTIAL_BOOTSTRAP_SAMPLE_MS 50U
#define CREDENTIAL_STORE_MUTEX_TIMEOUT_MS 250U
#define FP_MAINTENANCE_FINAL_SCREEN_MS 3000U

typedef enum {
    CREDENTIAL_SOURCE_RFID = 0,
    CREDENTIAL_SOURCE_FINGERPRINT = 1,
} credential_source_t;

typedef enum {
    RFID_EVENT_PRESENTED = 0,
    RFID_EVENT_OUTCOME,
} rfid_event_kind_t;

typedef struct {
    credential_source_t source;
    rfid_event_kind_t rfid_event_kind;
    tzm1026_scan_status_t fingerprint_status;
    uint8_t uid[10];
    uint8_t uid_length;
    uint32_t presentation_id;
    access_result_t access_result;
    bool unlock_commanded;
    char credential_hash[ACCESS_HASH_STRING_SIZE];
    uint16_t page_id;
    uint16_t match_score;
} credential_event_t;

typedef struct {
    uint32_t presentation_id;
    rfid_session_decision_t decision;
    char credential_hash[ACCESS_HASH_STRING_SIZE];
} rfid_decision_message_t;

typedef struct {
    char payload[1024];
} gateway_event_t;

typedef struct {
    bool active;
    fp_maintenance_ui_t state;
} fingerprint_ui_message_t;

static app_config_t s_config;
static credential_store_t s_credential_store;
static EventGroupHandle_t s_state_events;
static QueueHandle_t s_credential_queue;
static QueueHandle_t s_rfid_decision_queue;
static QueueHandle_t s_gateway_queue;
static QueueHandle_t s_fp_ui_queue;
static SemaphoreHandle_t s_credential_store_mutex;
static SemaphoreHandle_t s_access_mode_mutex;
static bool s_relay_ready;
static bool s_provisioned;
static bool s_provisioning_requested;
static bool s_enroll_button_ready;
static bool s_fp_enroll_button_ready;
static int64_t s_display_hold_until_ms;

static bool watchdog_subscribe(const char *task_name)
{
    esp_err_t error = esp_task_wdt_add(NULL);
    if (error != ESP_OK) {
        ESP_LOGW(TAG, "task=%s watchdog subscribe failed: %s",
                task_name, esp_err_to_name(error));
        return false;
    }
    return true;
}

static void delay_with_watchdog(uint32_t delay_ms, bool watchdog_registered)
{
    while (delay_ms > 0) {
        uint32_t slice_ms = delay_ms > 500 ? 500 : delay_ms;
        vTaskDelay(pdMS_TO_TICKS(slice_ms));
        if (watchdog_registered) (void)esp_task_wdt_reset();
        delay_ms -= slice_ms;
    }
}

static uint32_t next_backoff(uint32_t current_ms)
{
    return current_ms >= PERIPHERAL_RETRY_MAX_MS / 2
            ? PERIPHERAL_RETRY_MAX_MS : current_ms * 2;
}

static void log_task_started(const char *name)
{
    ESP_LOGI(TAG, "task=%s priority=%u core=%d stack_high_water=%u words",
            name, (unsigned)uxTaskPriorityGet(NULL), xPortGetCoreID(),
            (unsigned)uxTaskGetStackHighWaterMark(NULL));
}

static void maybe_log_stack(const char *name, int64_t *last_log_ms)
{
    int64_t now_ms = esp_timer_get_time() / 1000;
    if (now_ms - *last_log_ms >= 60000) {
        ESP_LOGI(TAG, "task=%s stack_high_water=%u words",
                name, (unsigned)uxTaskGetStackHighWaterMark(NULL));
        *last_log_ms = now_ms;
    }
}

static bool configure_enroll_button(void)
{
    gpio_config_t enroll_button_config = {
        .pin_bit_mask = 1ULL << BOARD_ENROLL_BUTTON_GPIO,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    esp_err_t error = gpio_config(&enroll_button_config);
    if (error != ESP_OK) {
        ESP_LOGW(TAG, "enrollment button unavailable; local enrollment and credential bootstrap disabled: %s",
                esp_err_to_name(error));
        return false;
    }
    return true;
}

static bool configure_fp_enroll_button(void)
{
    gpio_config_t button_config = {
        .pin_bit_mask = 1ULL << BOARD_FP_ENROLL_BUTTON_GPIO,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    esp_err_t error = gpio_config(&button_config);
    if (error != ESP_OK) {
        ESP_LOGW(TAG, "fingerprint enrollment button unavailable GPIO=%d: %s",
                BOARD_FP_ENROLL_BUTTON_GPIO, esp_err_to_name(error));
        return false;
    }
    ESP_LOGI(TAG, "fingerprint enrollment button GPIO=%d active_level=1 hold_ms=3000 internal_pulls=disabled",
            BOARD_FP_ENROLL_BUTTON_GPIO);
    return true;
}

static bool credential_store_lock(void)
{
    return s_credential_store_mutex != NULL &&
            xSemaphoreTake(s_credential_store_mutex,
                    pdMS_TO_TICKS(CREDENTIAL_STORE_MUTEX_TIMEOUT_MS)) == pdTRUE;
}

static void credential_store_unlock(void)
{
    if (s_credential_store_mutex != NULL) {
        (void)xSemaphoreGive(s_credential_store_mutex);
    }
}

static bool credential_store_ready_snapshot(void)
{
    if (!credential_store_lock()) return false;
    bool ready = s_credential_store.ready;
    credential_store_unlock();
    return ready;
}

static bool fingerprint_maintenance_active(void)
{
    return s_state_events != NULL &&
            (xEventGroupGetBits(s_state_events) &
                    STATE_FP_MAINTENANCE_ACTIVE) != 0;
}

static void publish_fp_ui(bool active, fp_maintenance_ui_t state)
{
    if (s_fp_ui_queue == NULL) return;
    fingerprint_ui_message_t message = {
        .active = active,
        .state = state,
    };
    if (xQueueOverwrite(s_fp_ui_queue, &message) != pdTRUE) {
        ESP_LOGW(TAG, "fingerprint maintenance UI update dropped active=%d state=%d",
                active, state);
    }
}

static bool startup_bootstrap_hold_completed(void)
{
    if (!s_enroll_button_ready) return false;

    relay_force_off();
    ESP_LOGW(TAG, "Credential store absent: press BOOT within 30 seconds, then hold continuously for 8 seconds to initialize local credentials");
    int64_t arm_deadline_ms = esp_timer_get_time() / 1000 +
            CREDENTIAL_BOOTSTRAP_ARM_WINDOW_MS;
    while (gpio_get_level(BOARD_ENROLL_BUTTON_GPIO) != 0 &&
            esp_timer_get_time() / 1000 < arm_deadline_ms) {
        vTaskDelay(pdMS_TO_TICKS(CREDENTIAL_BOOTSTRAP_SAMPLE_MS));
    }
    if (gpio_get_level(BOARD_ENROLL_BUTTON_GPIO) != 0) {
        ESP_LOGW(TAG, "Credential store bootstrap skipped: BOOT was not pressed during the startup window");
        return false;
    }

    ESP_LOGW(TAG, "Credential store bootstrap action detected: keep BOOT held for 8 seconds");
    int64_t started_ms = esp_timer_get_time() / 1000;
    while ((esp_timer_get_time() / 1000) - started_ms <
            CREDENTIAL_BOOTSTRAP_HOLD_MS) {
        if (gpio_get_level(BOARD_ENROLL_BUTTON_GPIO) != 0) {
            ESP_LOGW(TAG, "Credential store bootstrap cancelled: BOOT released before 8 seconds");
            return false;
        }
        vTaskDelay(pdMS_TO_TICKS(CREDENTIAL_BOOTSTRAP_SAMPLE_MS));
    }
    relay_force_off();
    return true;
}

static bool queue_credential(const credential_event_t *event)
{
    if (s_credential_queue == NULL || event == NULL) return false;
    if (xQueueSend(s_credential_queue, event, 0) != pdTRUE) {
        ESP_LOGE(TAG, "credential queue overflow source=%s depth=%u",
                event->source == CREDENTIAL_SOURCE_RFID ? "RFID" : "FINGERPRINT",
                (unsigned)uxQueueMessagesWaiting(s_credential_queue));
        return false;
    }
    return true;
}

static bool post_access_event(const char *json_payload)
{
    if (json_payload == NULL || !wifi_manager_is_connected()) return false;
    char url[128];
    int written = snprintf(url, sizeof(url), "http://%s:8080/api/readings",
            s_config.gateway_ip);
    if (written <= 0 || (size_t)written >= sizeof(url)) return false;

    size_t payload_length = strlen(json_payload);
    ingest_auth_headers_t auth_headers;
    if (!ingest_auth_sign(s_config.auth_key, json_payload, payload_length,
            &auth_headers)) {
        ESP_LOGW(TAG, "gateway upload skipped: request signing unavailable");
        return false;
    }
    esp_http_client_config_t configuration = {
        .url = url,
        .method = HTTP_METHOD_POST,
        .timeout_ms = 5000,
    };
    esp_http_client_handle_t client = esp_http_client_init(&configuration);
    if (client == NULL) return false;
    esp_http_client_set_post_field(client, json_payload, payload_length);
    esp_http_client_set_header(client, "Content-Type", "application/json");
    esp_http_client_set_header(client, "X-Auth-Timestamp", auth_headers.timestamp);
    esp_http_client_set_header(client, "X-Auth-Nonce", auth_headers.nonce);
    esp_http_client_set_header(client, "X-Auth-Signature", auth_headers.signature);
    esp_err_t error = esp_http_client_perform(client);
    int status = error == ESP_OK ? esp_http_client_get_status_code(client) : 0;
    esp_http_client_cleanup(client);
    if (error != ESP_OK || status < 200 || status >= 300) {
        ESP_LOGW(TAG, "gateway upload failed transport=%s HTTP=%d; local path unaffected",
                esp_err_to_name(error), status);
        return false;
    }
    ESP_LOGI(TAG, "gateway access event uploaded HTTP=%d", status);
    return true;
}

static void queue_gateway_event(const char *payload)
{
    if (!s_provisioned || payload == NULL || !wifi_manager_is_connected()) {
        ESP_LOGW(TAG, "gateway unavailable; local access event not uploaded");
        return;
    }
    gateway_event_t event;
    strlcpy(event.payload, payload, sizeof(event.payload));
    if (xQueueSend(s_gateway_queue, &event, 0) != pdTRUE) {
        ESP_LOGE(TAG, "gateway queue overflow depth=%u; local path unaffected",
                (unsigned)uxQueueMessagesWaiting(s_gateway_queue));
    }
}

static void record_access_attempt(access_credential_kind_t kind,
                                  access_result_t result,
                                  const char *credential_hash,
                                  int confidence,
                                  bool unlock_commanded)
{
    ESP_LOGI(TAG, "local access kind=%s result=%s relay_commanded=%d",
            kind == ACCESS_CREDENTIAL_RFID ? "RFID" : "FINGERPRINT",
            result == ACCESS_RESULT_GRANTED ? "granted" :
            (result == ACCESS_RESULT_DENIED ? "denied" : "sensor_error"),
            unlock_commanded);
    if (!fingerprint_maintenance_active()) {
        display_ssd1306_show_result(kind, result);
        s_display_hold_until_ms = esp_timer_get_time() / 1000 + 3000;
    }

    uint32_t sequence;
    if (!nvs_config_next_access_sequence(&sequence)) {
        ESP_LOGW(TAG, "audit sequence unavailable after local decision");
        return;
    }
    access_control_attempt_t attempt = {
        .credential_kind = kind,
        .hashed_credential_id = credential_hash,
        .result = result,
        .confidence = confidence,
        .unlock_commanded = unlock_commanded,
        .sequence = sequence,
        .observed_at_epoch_ms = ingest_auth_time_is_valid()
                ? (uint64_t)time(NULL) * 1000ULL : 0,
        .observed_at_uptime_ms = esp_timer_get_time() / 1000,
    };
    char event[1024];
    if (!access_control_pipeline_build_event(&attempt, event, sizeof(event))) {
        ESP_LOGW(TAG, "network audit event unavailable after local decision");
        return;
    }
    queue_gateway_event(event);
}

static void process_fingerprint_attempt(access_sensor_status_t sensor_status,
                                        const char *credential_hash,
                                        bool allowlisted,
                                        int confidence)
{
    access_authorization_decision_t decision =
            access_authorization_evaluate(sensor_status, allowlisted);
    bool relay_commanded = false;
    if (decision.should_unlock) {
        bool mode_locked = s_access_mode_mutex != NULL &&
                xSemaphoreTake(s_access_mode_mutex, 0) == pdTRUE;
        if (!mode_locked) {
            decision.result = ACCESS_RESULT_DENIED;
            decision.should_unlock = false;
            relay_force_off();
        } else if (fingerprint_maintenance_active()) {
            decision.result = ACCESS_RESULT_DENIED;
            decision.should_unlock = false;
            relay_force_off();
            (void)xSemaphoreGive(s_access_mode_mutex);
        } else {
            relay_request_result_t hold_result = s_relay_ready
                    ? relay_hold_on_while_card_present() : RELAY_REQUEST_FAILED;
            if (hold_result == RELAY_REQUEST_FAILED) {
                decision.result = ACCESS_RESULT_SENSOR_ERROR;
                decision.should_unlock = false;
                relay_force_off();
            } else if (hold_result == RELAY_REQUEST_ACCEPTED) {
                relay_request_result_t release_result =
                        relay_release_after_5000_ms();
                if (release_result == RELAY_REQUEST_FAILED) {
                    decision.result = ACCESS_RESULT_SENSOR_ERROR;
                    decision.should_unlock = false;
                    relay_force_off();
                } else {
                    relay_commanded = true;
                }
            }
            (void)xSemaphoreGive(s_access_mode_mutex);
        }
        /* ALREADY_SATISFIED is an idempotent duplicate. It remains granted,
         * does not reschedule another owner's release, and is never converted
         * into sensor_error. */
    }
    record_access_attempt(ACCESS_CREDENTIAL_FINGERPRINT, decision.result,
            credential_hash, confidence, relay_commanded);
}

static void enroll_presented_card(const uint8_t *uid, uint8_t uid_length)
{
    relay_force_off();
    char hash[ACCESS_HASH_STRING_SIZE] = {0};
    bool already_enrolled = false;
    bool enrolled = false;
    if (credential_store_lock()) {
        enrolled = credential_store_enroll_rfid(&s_credential_store,
                uid, uid_length, hash, sizeof(hash), &already_enrolled);
        credential_store_unlock();
    } else {
        ESP_LOGE(TAG, "RFID enrollment refused: credential-store mutex unavailable");
    }
    if (!enrolled) ESP_LOGE(TAG, "RFID enrollment failed; allowlist unchanged");
    else ESP_LOGI(TAG, "RFID enrollment result=%s hash=%s",
            already_enrolled ? "already_present" : "added", hash);
    display_ssd1306_show_enroll_result(enrolled, already_enrolled);
    s_display_hold_until_ms = esp_timer_get_time() / 1000 + 3000;
}

static bool queue_rfid_decision(const rfid_decision_message_t *decision)
{
    if (s_rfid_decision_queue == NULL || decision == NULL) return false;
    if (xQueueSend(s_rfid_decision_queue, decision, 0) == pdTRUE) return true;
    ESP_LOGE(TAG, "RFID decision queue overflow presentation=%lu depth=%u; forcing OFF",
            (unsigned long)decision->presentation_id,
            (unsigned)uxQueueMessagesWaiting(s_rfid_decision_queue));
    relay_force_off();
    return false;
}

static void handle_credential_event(const credential_event_t *event,
                                    bool enrollment_open,
                                    bool fp_maintenance_active)
{
    if (event->source == CREDENTIAL_SOURCE_RFID) {
        if (event->rfid_event_kind == RFID_EVENT_OUTCOME) {
            record_access_attempt(ACCESS_CREDENTIAL_RFID,
                    event->access_result,
                    event->credential_hash[0] == '\0'
                            ? NULL : event->credential_hash,
                    100, event->unlock_commanded);
            return;
        }

        rfid_decision_message_t decision = {
            .presentation_id = event->presentation_id,
            .decision = RFID_SESSION_DECISION_DENIED,
        };
        if (fp_maintenance_active) {
            relay_force_off();
            ESP_LOGW(TAG, "RFID presentation denied during fingerprint maintenance presentation=%lu",
                    (unsigned long)event->presentation_id);
            (void)queue_rfid_decision(&decision);
            return;
        }
        if (enrollment_open) {
            enroll_presented_card(event->uid, event->uid_length);
            decision.decision = RFID_SESSION_DECISION_ENROLLMENT_HANDLED;
            (void)queue_rfid_decision(&decision);
            return;
        }
        if (!credential_store_lock()) {
            decision.decision = RFID_SESSION_DECISION_CREDENTIAL_ERROR;
        } else {
            if (!s_credential_store.ready) {
                decision.decision = RFID_SESSION_DECISION_CREDENTIAL_ERROR;
            } else {
                bool allowlisted = credential_store_authorize_rfid(
                        &s_credential_store, event->uid, event->uid_length,
                        decision.credential_hash,
                        sizeof(decision.credential_hash));
                decision.decision = allowlisted
                        ? RFID_SESSION_DECISION_AUTHORIZED
                        : RFID_SESSION_DECISION_DENIED;
            }
            credential_store_unlock();
        }
        if (!queue_rfid_decision(&decision)) {
            record_access_attempt(ACCESS_CREDENTIAL_RFID,
                    ACCESS_RESULT_SENSOR_ERROR,
                    decision.credential_hash[0] == '\0'
                            ? NULL : decision.credential_hash,
                    100, false);
        }
        return;
    }

    if (fp_maintenance_active) {
        relay_force_off();
        ESP_LOGW(TAG, "fingerprint access event ignored during maintenance");
        return;
    }

    if (event->fingerprint_status == TZM1026_SCAN_MATCH) {
        char hash[ACCESS_HASH_STRING_SIZE] = {0};
        bool allowlisted = false;
        if (credential_store_lock()) {
            allowlisted = credential_store_authorize_fingerprint(
                    &s_credential_store, event->page_id, hash, sizeof(hash));
            credential_store_unlock();
        }
        process_fingerprint_attempt(ACCESS_SENSOR_CREDENTIAL,
                hash[0] == '\0' ? NULL : hash, allowlisted, event->match_score);
    } else if (event->fingerprint_status == TZM1026_SCAN_NO_MATCH) {
        process_fingerprint_attempt(ACCESS_SENSOR_NO_MATCH, NULL, false, 0);
    }
}

static void access_ui_task(void *context)
{
    (void)context;
    bool watchdog_registered = watchdog_subscribe("access_ui");
    log_task_started("access_ui");
    int64_t last_stack_log_ms = 0;
    int64_t enroll_button_pressed_since_ms = 0;
    int64_t enroll_window_deadline_ms = 0;
    int64_t next_display_retry_ms = 0;
    uint32_t display_backoff_ms = PERIPHERAL_RETRY_INITIAL_MS;
    bool enroll_button_armed = s_enroll_button_ready &&
            gpio_get_level(BOARD_ENROLL_BUTTON_GPIO) != 0;
    bool fp_ui_active = false;
    fp_maintenance_ui_t fp_ui_state = FP_MAINTENANCE_UI_START;

    for (;;) {
        int64_t now_ms = esp_timer_get_time() / 1000;
        fingerprint_ui_message_t fp_ui_message;
        while (xQueueReceive(s_fp_ui_queue, &fp_ui_message, 0) == pdTRUE) {
            fp_ui_active = fp_ui_message.active;
            fp_ui_state = fp_ui_message.state;
        }
        if (!display_ssd1306_is_ready() && now_ms >= next_display_retry_ms) {
            if (display_ssd1306_init()) {
                display_backoff_ms = PERIPHERAL_RETRY_INITIAL_MS;
                display_ssd1306_show_boot();
            } else {
                ESP_LOGW(TAG, "OLED retry in %lu ms", (unsigned long)display_backoff_ms);
                next_display_retry_ms = now_ms + display_backoff_ms;
                display_backoff_ms = next_backoff(display_backoff_ms);
            }
        }

        EventBits_t states = xEventGroupGetBits(s_state_events);
        bool rfid_ready = (states & STATE_RFID_READY) != 0;
        bool fingerprint_ready = (states & STATE_FINGERPRINT_READY) != 0;
        bool ble_ready = (states & STATE_BLE_READY) != 0;
        bool fp_maintenance = (states & STATE_FP_MAINTENANCE_ACTIVE) != 0;

        if (fp_maintenance && enroll_window_deadline_ms != 0) {
            enroll_window_deadline_ms = 0;
            relay_force_off();
            ESP_LOGW(TAG, "RFID enrollment window closed for fingerprint maintenance");
        }
        if (fp_ui_active) {
            display_ssd1306_show_fp_maintenance(fp_ui_state);
        }

        int enroll_button_level = s_enroll_button_ready
                ? gpio_get_level(BOARD_ENROLL_BUTTON_GPIO) : 1;
        if (!enroll_button_armed) {
            if (enroll_button_level != 0) {
                enroll_button_armed = true;
                ESP_LOGI(TAG, "BOOT released after startup; runtime RFID enrollment action armed");
            }
            enroll_button_pressed_since_ms = 0;
        } else if (!fp_maintenance && rfid_ready &&
                enroll_button_level == 0 &&
                credential_store_ready_snapshot()) {
            if (enroll_button_pressed_since_ms == 0) enroll_button_pressed_since_ms = now_ms;
            if (enroll_window_deadline_ms == 0 &&
                    now_ms - enroll_button_pressed_since_ms >= BOARD_ENROLL_BUTTON_HOLD_MS) {
                enroll_window_deadline_ms = now_ms + BOARD_ENROLL_WINDOW_MS;
                relay_force_off();
                ESP_LOGI(TAG, "RFID enrollment window open for %d seconds",
                        BOARD_ENROLL_WINDOW_MS / 1000);
            }
        } else {
            enroll_button_pressed_since_ms = 0;
        }
        if (enroll_window_deadline_ms != 0 && now_ms > enroll_window_deadline_ms) {
            enroll_window_deadline_ms = 0;
            ESP_LOGI(TAG, "RFID enrollment window expired");
        }

        credential_event_t event;
        if (xQueueReceive(s_credential_queue, &event, pdMS_TO_TICKS(200)) == pdTRUE) {
            bool maintenance_now = fingerprint_maintenance_active();
            bool enrollment_open = !maintenance_now &&
                    enroll_window_deadline_ms != 0;
            if (maintenance_now) enroll_window_deadline_ms = 0;
            if (event.source == CREDENTIAL_SOURCE_RFID &&
                    event.rfid_event_kind == RFID_EVENT_PRESENTED &&
                    enrollment_open) {
                enroll_window_deadline_ms = 0;
            }
            handle_credential_event(&event, enrollment_open, maintenance_now);
            memset(&event, 0, sizeof(event));
        } else if (now_ms >= s_display_hold_until_ms) {
            if (fp_ui_active) {
                display_ssd1306_show_fp_maintenance(fp_ui_state);
            } else if (enroll_window_deadline_ms != 0) {
                display_ssd1306_show_enroll_open();
            } else if (!rfid_ready && !fingerprint_ready) {
                display_ssd1306_show_no_reader();
            } else if (s_provisioning_requested) {
                display_ssd1306_show_provisioning(
                        rfid_ready, fingerprint_ready, ble_ready);
            } else {
                display_ssd1306_show_ready(rfid_ready, fingerprint_ready,
                        wifi_manager_is_connected());
            }
        }

        maybe_log_stack("access_ui", &last_stack_log_ms);
        if (watchdog_registered) (void)esp_task_wdt_reset();
    }
}

static void rfid_task(void *context)
{
    (void)context;
    bool watchdog_registered = watchdog_subscribe("rfid");
    log_task_started("rfid");
    bool ready = false;
    uint32_t retry_ms = PERIPHERAL_RETRY_INITIAL_MS;
    int64_t last_stack_log_ms = 0;
    rfid_session_t session;
    rfid_session_init(&session);

    for (;;) {
        if (!ready) {
            xEventGroupClearBits(s_state_events, STATE_RFID_READY);
            ready = mfrc522_init(BOARD_SPI_HOST, BOARD_RC522_MOSI_GPIO,
                    BOARD_RC522_MISO_GPIO, BOARD_RC522_SCK_GPIO,
                    BOARD_RC522_CS_GPIO, BOARD_RC522_RST_GPIO);
            if (ready) {
                xEventGroupSetBits(s_state_events, STATE_RFID_READY);
                retry_ms = PERIPHERAL_RETRY_INITIAL_MS;
            } else {
                ESP_LOGW(TAG, "RC522 unavailable; retry in %lu ms",
                        (unsigned long)retry_ms);
                delay_with_watchdog(retry_ms, watchdog_registered);
                retry_ms = next_backoff(retry_ms);
                continue;
            }
        }

        rfid_decision_message_t decision;
        while (xQueueReceive(s_rfid_decision_queue, &decision, 0) == pdTRUE) {
            bool access_mode_locked = false;
            if (decision.decision == RFID_SESSION_DECISION_AUTHORIZED) {
                access_mode_locked = s_access_mode_mutex != NULL &&
                        xSemaphoreTake(s_access_mode_mutex, 0) == pdTRUE;
                if (!access_mode_locked || fingerprint_maintenance_active()) {
                    if (access_mode_locked) {
                        (void)xSemaphoreGive(s_access_mode_mutex);
                        access_mode_locked = false;
                    }
                    decision.decision = RFID_SESSION_DECISION_DENIED;
                    memset(decision.credential_hash, 0,
                            sizeof(decision.credential_hash));
                    relay_force_off();
                    ESP_LOGW(TAG, "RFID authorization suppressed by fingerprint maintenance presentation=%lu",
                            (unsigned long)decision.presentation_id);
                }
            }
            rfid_session_state_t previous_state = session.state;
            rfid_session_actions_t actions = rfid_session_decide(&session,
                    decision.presentation_id, decision.decision,
                    esp_timer_get_time());
            if (actions == RFID_SESSION_ACTION_NONE) {
                if (access_mode_locked) {
                    (void)xSemaphoreGive(s_access_mode_mutex);
                }
                ESP_LOGW(TAG, "RFID stale decision ignored presentation=%lu state=%s",
                        (unsigned long)decision.presentation_id,
                        rfid_session_state_name(session.state));
                memset(&decision, 0, sizeof(decision));
                continue;
            }

            if ((actions & RFID_SESSION_ACTION_FORCE_RELAY_OFF) != 0U) {
                relay_force_off();
            }

            access_result_t result = ACCESS_RESULT_SENSOR_ERROR;
            bool unlock_commanded = false;
            if ((actions & RFID_SESSION_ACTION_HOLD_RELAY) != 0U) {
                relay_request_result_t hold_result = s_relay_ready
                        ? relay_hold_on_while_card_present()
                        : RELAY_REQUEST_FAILED;
                if (hold_result == RELAY_REQUEST_FAILED) {
                    ESP_LOGE(TAG, "RFID relay HOLD request failed presentation=%lu; forcing OFF and recovering",
                            (unsigned long)decision.presentation_id);
                    (void)rfid_session_fail_safe(&session, true,
                            esp_timer_get_time());
                    relay_force_off();
                    mfrc522_deinit();
                    ready = false;
                    xEventGroupClearBits(s_state_events, STATE_RFID_READY);
                    result = ACCESS_RESULT_SENSOR_ERROR;
                } else {
                    result = ACCESS_RESULT_GRANTED;
                    unlock_commanded = true;
                }
            } else if (session.outcome == RFID_SESSION_OUTCOME_DENIED) {
                result = ACCESS_RESULT_DENIED;
            } else if (session.outcome == RFID_SESSION_OUTCOME_SENSOR_ERROR) {
                result = ACCESS_RESULT_SENSOR_ERROR;
            }

            if ((actions & RFID_SESSION_ACTION_OUTCOME_READY) != 0U) {
                credential_event_t outcome = {
                    .source = CREDENTIAL_SOURCE_RFID,
                    .rfid_event_kind = RFID_EVENT_OUTCOME,
                    .presentation_id = decision.presentation_id,
                    .access_result = result,
                    .unlock_commanded = unlock_commanded,
                };
                strlcpy(outcome.credential_hash, decision.credential_hash,
                        sizeof(outcome.credential_hash));
                if (!queue_credential(&outcome)) {
                    ESP_LOGE(TAG, "RFID outcome queue overflow presentation=%lu; forcing OFF and recovering",
                            (unsigned long)decision.presentation_id);
                    (void)rfid_session_fail_safe(&session, true,
                            esp_timer_get_time());
                    relay_force_off();
                    mfrc522_deinit();
                    ready = false;
                    xEventGroupClearBits(s_state_events, STATE_RFID_READY);
                }
                memset(&outcome, 0, sizeof(outcome));
            }
            if (access_mode_locked) {
                (void)xSemaphoreGive(s_access_mode_mutex);
            }
            if (previous_state != session.state) {
                ESP_LOGI(TAG, "RFID session state=%s -> %s presentation=%lu",
                        rfid_session_state_name(previous_state),
                        rfid_session_state_name(session.state),
                        (unsigned long)decision.presentation_id);
            }
            memset(&decision, 0, sizeof(decision));
        }

        if (!ready) {
            maybe_log_stack("rfid", &last_stack_log_ms);
            delay_with_watchdog(50, watchdog_registered);
            continue;
        }

        uint8_t uid[10];
        uint8_t uid_length = 0;
        mfrc522_status_t status = mfrc522_read_card_uid(uid, sizeof(uid), &uid_length);
        int64_t now_us = esp_timer_get_time();
        rfid_session_state_t previous_state = session.state;
        rfid_session_actions_t actions;
        if (status == MFRC522_UID_OK) {
            actions = rfid_session_observe_uid(&session, uid, uid_length,
                    now_us);
        } else if (status == MFRC522_NO_CARD) {
            actions = rfid_session_observe_no_card(&session, now_us);
        } else {
            actions = rfid_session_observe_error(&session, now_us);
            ESP_LOGW(TAG, "RC522 communication failure status=%d consecutive=%lu",
                    status, (unsigned long)session.consecutive_failures);
        }

        if ((actions & RFID_SESSION_ACTION_PRESENTATION) != 0U) {
            credential_event_t event = {
                .source = CREDENTIAL_SOURCE_RFID,
                .rfid_event_kind = RFID_EVENT_PRESENTED,
                .uid_length = session.uid_length,
                .presentation_id = session.presentation_id,
            };
            memcpy(event.uid, session.uid, session.uid_length);
            if (!queue_credential(&event)) {
                ESP_LOGE(TAG, "RFID presentation queue overflow presentation=%lu; forcing OFF and recovering",
                        (unsigned long)session.presentation_id);
                actions |= rfid_session_fail_safe(&session, true, now_us);
            } else {
                ESP_LOGI(TAG, "RFID physical presentation latched presentation=%lu uid_length=%u",
                        (unsigned long)session.presentation_id,
                        session.uid_length);
            }
            memset(&event, 0, sizeof(event));
        }
        if ((actions & RFID_SESSION_ACTION_ABNORMAL_REPLACEMENT) != 0U) {
            ESP_LOGE(TAG, "RFID abnormal UID replacement before confirmed empty boundary; forcing OFF and requiring 500 ms empty field");
        }
        if ((actions & RFID_SESSION_ACTION_FORCE_RELAY_OFF) != 0U) {
            relay_force_off();
        }
        if ((actions & RFID_SESSION_ACTION_RELEASE_RELAY_AFTER_HOLD) != 0U) {
            relay_request_result_t release_result =
                    relay_release_after_5000_ms();
            if (release_result == RELAY_REQUEST_FAILED) {
                ESP_LOGE(TAG, "RFID release scheduling failed; forcing OFF and recovering");
                actions |= rfid_session_fail_safe(&session, true, now_us);
                relay_force_off();
            } else {
                ESP_LOGI(TAG, "RFID removal confirmed empty_ms=500; relay release scheduled hold_ms=5000 presentation=%lu",
                        (unsigned long)session.presentation_id);
            }
        }
        if ((actions & RFID_SESSION_ACTION_RECOVER_READER) != 0U) {
            ESP_LOGE(TAG, "RC522 recovery: deinitializing after bounded fail-safe");
            mfrc522_deinit();
            ready = false;
            xEventGroupClearBits(s_state_events, STATE_RFID_READY);
        }
        bool debounce_sample_transition =
                (previous_state == RFID_SESSION_REMOVAL_DEBOUNCE &&
                 (session.state == RFID_SESSION_DECISION_PENDING ||
                  session.state == RFID_SESSION_AUTHORIZED_PRESENT ||
                  session.state == RFID_SESSION_DENIED_PRESENT)) ||
                (session.state == RFID_SESSION_REMOVAL_DEBOUNCE &&
                 (previous_state == RFID_SESSION_DECISION_PENDING ||
                  previous_state == RFID_SESSION_AUTHORIZED_PRESENT ||
                  previous_state == RFID_SESSION_DENIED_PRESENT));
        if (previous_state != session.state && !debounce_sample_transition) {
            ESP_LOGI(TAG, "RFID session state=%s -> %s presentation=%lu",
                    rfid_session_state_name(previous_state),
                    rfid_session_state_name(session.state),
                    (unsigned long)session.presentation_id);
        }

        if (ready) {
            previous_state = session.state;
            actions = rfid_session_tick(&session, esp_timer_get_time());
            if (previous_state != session.state) {
                ESP_LOGI(TAG, "RFID session state=%s -> %s reason=post-removal-hold-complete",
                        rfid_session_state_name(previous_state),
                        rfid_session_state_name(session.state));
            }
            if ((actions & RFID_SESSION_ACTION_FORCE_RELAY_OFF) != 0U) {
                relay_force_off();
            }
        }

        memset(uid, 0, sizeof(uid));
        maybe_log_stack("rfid", &last_stack_log_ms);
        delay_with_watchdog(50, watchdog_registered);
    }
}

typedef enum {
    FINGERPRINT_OFFLINE = 0,
    FINGERPRINT_READY,
    FINGERPRINT_TOUCH_DETECTED,
    FINGERPRINT_COMMAND_IN_PROGRESS,
    FINGERPRINT_WAIT_FINGER_RELEASE,
    FINGERPRINT_RECOVERING,
} fingerprint_state_t;

static const char *fingerprint_state_name(fingerprint_state_t state)
{
    switch (state) {
    case FINGERPRINT_OFFLINE: return "OFFLINE";
    case FINGERPRINT_READY: return "READY";
    case FINGERPRINT_TOUCH_DETECTED: return "TOUCH_DETECTED";
    case FINGERPRINT_COMMAND_IN_PROGRESS: return "COMMAND_IN_PROGRESS";
    case FINGERPRINT_WAIT_FINGER_RELEASE: return "WAIT_FINGER_RELEASE";
    case FINGERPRINT_RECOVERING: return "RECOVERING";
    default: return "UNKNOWN";
    }
}

static void fingerprint_set_state(fingerprint_state_t *state,
                                  fingerprint_state_t next,
                                  const char *reason)
{
    if (*state == next) return;
    ESP_LOGI(TAG, "fingerprint state=%s -> %s reason=%s",
            fingerprint_state_name(*state), fingerprint_state_name(next), reason);
    *state = next;
}

static void fp_maintenance_relay_off(void *context)
{
    (void)context;
    relay_force_off();
}

static bool fp_maintenance_module_ready(void *context)
{
    (void)context;
    return tzm1026_is_ready();
}

static bool fp_maintenance_resync(void *context)
{
    (void)context;
    return tzm1026_recover();
}

static bool fp_maintenance_get_user_count(void *context, uint16_t *out_count)
{
    (void)context;
    return tzm1026_get_user_count(out_count);
}

static bool fp_maintenance_get_unused_user_id(void *context,
                                              uint16_t *out_user_id)
{
    (void)context;
    return tzm1026_get_unused_user_id(out_user_id);
}

static void fp_maintenance_show(void *context, fp_maintenance_ui_t state)
{
    (void)context;
    publish_fp_ui(true, state);
    ESP_LOGI(TAG, "fingerprint maintenance ui_state=%d", state);
}

static tzm1026_op_status_t fp_maintenance_enroll(void *context,
                                                uint16_t user_id)
{
    (void)context;
    return tzm1026_enroll_3c3r(user_id, fp_maintenance_show, NULL);
}

static bool fp_maintenance_delete_module_user(void *context, uint16_t user_id)
{
    (void)context;
    if (!tzm1026_is_ready() && !tzm1026_recover()) return false;
    return tzm1026_delete_user(user_id);
}

static bool fp_maintenance_store_enroll(void *context, uint16_t user_id,
                                        bool *out_already_enrolled)
{
    (void)context;
    if (!credential_store_lock()) return false;
    bool result = credential_store_enroll_fingerprint(&s_credential_store,
            user_id, out_already_enrolled);
    credential_store_unlock();
    return result;
}

static bool fp_maintenance_store_delete(void *context, uint16_t user_id)
{
    (void)context;
    if (!credential_store_lock()) return false;
    bool result = credential_store_delete_fingerprint(&s_credential_store,
            user_id);
    credential_store_unlock();
    return result;
}

static fp_maintenance_result_t run_fingerprint_maintenance(void)
{
    const fp_maintenance_ops_t operations = {
        .ctx = NULL,
        .relay_force_off = fp_maintenance_relay_off,
        .module_ready = fp_maintenance_module_ready,
        .resync = fp_maintenance_resync,
        .get_user_count = fp_maintenance_get_user_count,
        .get_unused_user_id = fp_maintenance_get_unused_user_id,
        .enroll_3c3r = fp_maintenance_enroll,
        .delete_module_user = fp_maintenance_delete_module_user,
        .store_enroll = fp_maintenance_store_enroll,
        .store_delete = fp_maintenance_store_delete,
        .show = fp_maintenance_show,
    };
    return fp_maintenance_run_enrollment(&operations);
}

static void fingerprint_task(void *context)
{
    (void)context;
    bool watchdog_registered = watchdog_subscribe("fingerprint");
    log_task_started("fingerprint");
    fingerprint_state_t state = FINGERPRINT_OFFLINE;
    uint32_t retry_ms = PERIPHERAL_RETRY_INITIAL_MS;
    int observed_touch_level = -2;
    int stable_touch_level = -2;
    int64_t observed_since_ms = 0;
    int64_t last_stack_log_ms = 0;
    fingerprint_button_t enrollment_button;
    fingerprint_button_init(&enrollment_button);

    for (;;) {
        if (state == FINGERPRINT_OFFLINE) {
            xEventGroupClearBits(s_state_events, STATE_FINGERPRINT_READY);
            bool ready = tzm1026_init(BOARD_TZM_UART, BOARD_TZM_ESP_TX_GPIO,
                    BOARD_TZM_ESP_RX_GPIO, BOARD_TZM_TOUCH_OUT_GPIO,
                    BOARD_TZM_TOUCH_ACTIVE_LEVEL, BOARD_TZM_BAUD_RATE);
            if (watchdog_registered) (void)esp_task_wdt_reset();
            if (ready) {
                xEventGroupSetBits(s_state_events, STATE_FINGERPRINT_READY);
                retry_ms = PERIPHERAL_RETRY_INITIAL_MS;
                int level = tzm1026_touch_level();
                observed_touch_level = level;
                stable_touch_level = level;
                observed_since_ms = esp_timer_get_time() / 1000;
                ESP_LOGI(TAG, "TZM1026 TOUCH_OUT level=%d active_level=%d touched=%d",
                        level, BOARD_TZM_TOUCH_ACTIVE_LEVEL,
                        level == BOARD_TZM_TOUCH_ACTIVE_LEVEL);
                fingerprint_set_state(&state,
                        level == BOARD_TZM_TOUCH_ACTIVE_LEVEL
                                ? FINGERPRINT_WAIT_FINGER_RELEASE
                                : FINGERPRINT_READY,
                        level == BOARD_TZM_TOUCH_ACTIVE_LEVEL
                                ? "finger already present after startup"
                                : "handshake and probe valid");
            } else {
                ESP_LOGW(TAG, "TZM1026 unavailable; retry in %lu ms",
                        (unsigned long)retry_ms);
                delay_with_watchdog(retry_ms, watchdog_registered);
                retry_ms = next_backoff(retry_ms);
                continue;
            }
        }

        if (state == FINGERPRINT_RECOVERING) {
            xEventGroupClearBits(s_state_events, STATE_FINGERPRINT_READY);
            bool recovered = tzm1026_recover();
            if (watchdog_registered) (void)esp_task_wdt_reset();
            if (!recovered) {
                ESP_LOGW(TAG, "TZM1026 bounded recovery failed; retry in %lu ms",
                        (unsigned long)retry_ms);
                delay_with_watchdog(retry_ms, watchdog_registered);
                retry_ms = next_backoff(retry_ms);
                continue;
            }
            xEventGroupSetBits(s_state_events, STATE_FINGERPRINT_READY);
            retry_ms = PERIPHERAL_RETRY_INITIAL_MS;
            int level = tzm1026_touch_level();
            observed_touch_level = level;
            stable_touch_level = level;
            observed_since_ms = esp_timer_get_time() / 1000;
            fingerprint_set_state(&state,
                    level == BOARD_TZM_TOUCH_ACTIVE_LEVEL
                            ? FINGERPRINT_WAIT_FINGER_RELEASE
                            : FINGERPRINT_READY,
                    level == BOARD_TZM_TOUCH_ACTIVE_LEVEL
                            ? "recovered while finger remains present"
                            : "bounded resynchronization and probe valid");
        }

        int fp_button_level = s_fp_enroll_button_ready
                ? gpio_get_level(BOARD_FP_ENROLL_BUTTON_GPIO) : 0;
        bool enrollment_requested = fingerprint_button_poll(&enrollment_button,
                fp_button_level, esp_timer_get_time());
        if (enrollment_requested) {
            bool store_ready = credential_store_ready_snapshot();
            if (state != FINGERPRINT_READY || !tzm1026_is_ready() ||
                    !store_ready) {
                relay_force_off();
                ESP_LOGW(TAG, "fingerprint enrollment request refused state=%s module_ready=%d credential_store_ready=%d",
                        fingerprint_state_name(state), tzm1026_is_ready(),
                        store_ready);
            } else {
                bool maintenance_lock_acquired = s_access_mode_mutex != NULL &&
                        xSemaphoreTake(s_access_mode_mutex,
                                pdMS_TO_TICKS(CREDENTIAL_STORE_MUTEX_TIMEOUT_MS)) == pdTRUE;
                if (!maintenance_lock_acquired) {
                    relay_force_off();
                    ESP_LOGW(TAG, "fingerprint enrollment request refused: access mode busy");
                    continue;
                }
                relay_force_off();
                xEventGroupSetBits(s_state_events,
                        STATE_FP_MAINTENANCE_ACTIVE);
                publish_fp_ui(true, FP_MAINTENANCE_UI_START);
                ESP_LOGI(TAG, "fingerprint enrollment requested by GPIO%d hold_ms=3000",
                        BOARD_FP_ENROLL_BUTTON_GPIO);

                fp_maintenance_result_t result =
                        run_fingerprint_maintenance();
                relay_force_off();
                ESP_LOGI(TAG, "fingerprint maintenance result=%d module_ready=%d",
                        result, tzm1026_is_ready());
                delay_with_watchdog(FP_MAINTENANCE_FINAL_SCREEN_MS,
                        watchdog_registered);

                if (result == FP_MAINTENANCE_SUCCESS) {
                    ESP_LOGI(TAG, "fingerprint enrollment persisted and verified; restarting node");
                    esp_restart();
                }

                publish_fp_ui(false, FP_MAINTENANCE_UI_FAILED);
                xEventGroupClearBits(s_state_events,
                        STATE_FP_MAINTENANCE_ACTIVE);
                (void)xSemaphoreGive(s_access_mode_mutex);

                int level = tzm1026_touch_level();
                observed_touch_level = level;
                stable_touch_level = level;
                observed_since_ms = esp_timer_get_time() / 1000;
                if (!tzm1026_is_ready()) {
                    xEventGroupClearBits(s_state_events,
                            STATE_FINGERPRINT_READY);
                    fingerprint_set_state(&state, FINGERPRINT_RECOVERING,
                            "maintenance left module unsynchronized");
                } else {
                    fingerprint_set_state(&state,
                            level == BOARD_TZM_TOUCH_ACTIVE_LEVEL
                                    ? FINGERPRINT_WAIT_FINGER_RELEASE
                                    : FINGERPRINT_READY,
                            level == BOARD_TZM_TOUCH_ACTIVE_LEVEL
                                    ? "maintenance complete; require finger release"
                                    : "maintenance complete");
                }
                continue;
            }
        }

        int64_t now_ms = esp_timer_get_time() / 1000;
        int touch_level = tzm1026_touch_level();
        if (touch_level != observed_touch_level) {
            ESP_LOGI(TAG, "TZM1026 TOUCH_OUT level=%d active_level=%d touched=%d",
                    touch_level, BOARD_TZM_TOUCH_ACTIVE_LEVEL,
                    touch_level == BOARD_TZM_TOUCH_ACTIVE_LEVEL);
            observed_touch_level = touch_level;
            observed_since_ms = now_ms;
        }

        uint32_t debounce_ms = observed_touch_level == BOARD_TZM_TOUCH_ACTIVE_LEVEL
                ? 50U : 75U;
        if (observed_touch_level >= 0 && stable_touch_level != observed_touch_level &&
                now_ms - observed_since_ms >= debounce_ms) {
            stable_touch_level = observed_touch_level;
            ESP_LOGI(TAG, "TZM1026 TOUCH_OUT debounced_level=%d debounce_ms=%u",
                    stable_touch_level, (unsigned)debounce_ms);
        }

        if (state == FINGERPRINT_READY &&
                stable_touch_level == BOARD_TZM_TOUCH_ACTIVE_LEVEL) {
            fingerprint_set_state(&state, FINGERPRINT_TOUCH_DETECTED,
                    "active-high touch debounced");
        }

        if (state == FINGERPRINT_TOUCH_DETECTED) {
            fingerprint_set_state(&state, FINGERPRINT_COMMAND_IN_PROGRESS,
                    "starting touch-gated command 0x0C");
        }

        if (state == FINGERPRINT_COMMAND_IN_PROGRESS) {
            uint16_t page_id = 0;
            uint16_t match_score = 0;
            tzm1026_scan_status_t status = tzm1026_scan_finger(
                    &page_id, &match_score);
            if (watchdog_registered) (void)esp_task_wdt_reset();
            if (status == TZM1026_SCAN_MATCH || status == TZM1026_SCAN_NO_MATCH) {
                credential_event_t event = {
                    .source = CREDENTIAL_SOURCE_FINGERPRINT,
                    .fingerprint_status = status,
                    .page_id = page_id,
                    .match_score = match_score,
                };
                (void)queue_credential(&event);
                if (status == TZM1026_SCAN_MATCH) {
                    ESP_LOGI(TAG, "fingerprint scan result=MATCH user_id=%u confidence=not_reported",
                            page_id);
                } else {
                    ESP_LOGI(TAG, "fingerprint scan result=NO_MATCH");
                }
            } else if (status != TZM1026_SCAN_NO_FINGER) {
                ESP_LOGW(TAG, "TZM1026 command result status=%d ready=%d",
                        status, tzm1026_is_ready());
            }

            if (!tzm1026_is_ready()) {
                xEventGroupClearBits(s_state_events, STATE_FINGERPRINT_READY);
                fingerprint_set_state(&state, FINGERPRINT_RECOVERING,
                        "transaction lost synchronization");
            } else {
                fingerprint_set_state(&state, FINGERPRINT_WAIT_FINGER_RELEASE,
                        "command completed; require release before next scan");
            }
        }

        if (state == FINGERPRINT_WAIT_FINGER_RELEASE &&
                stable_touch_level >= 0 &&
                stable_touch_level != BOARD_TZM_TOUCH_ACTIVE_LEVEL) {
            fingerprint_set_state(&state, FINGERPRINT_READY,
                    "inactive level debounced; rearmed");
        }
        maybe_log_stack("fingerprint", &last_stack_log_ms);
        delay_with_watchdog(25, watchdog_registered);
    }
}

static void gateway_upload_task(void *context)
{
    (void)context;
    log_task_started("gateway_upload");
    gateway_event_t event;
    int64_t last_stack_log_ms = 0;
    for (;;) {
        if (xQueueReceive(s_gateway_queue, &event, portMAX_DELAY) == pdTRUE) {
            (void)post_access_event(event.payload);
            memset(&event, 0, sizeof(event));
        }
        maybe_log_stack("gateway_upload", &last_stack_log_ms);
    }
}

static void network_supervisor_task(void *context)
{
    (void)context;
    log_task_started("network_supervisor");
    uint32_t retry_ms = PERIPHERAL_RETRY_INITIAL_MS;
    const unsigned max_start_attempts = 5;

    if (s_provisioned) {
        for (unsigned attempt = 1; attempt <= max_start_attempts; attempt++) {
            if (wifi_manager_init() &&
                    wifi_manager_connect(s_config.wifi_ssid, s_config.wifi_pass)) {
                ingest_auth_time_sync_start();
                ESP_LOGI(TAG, "Wi-Fi startup accepted on attempt=%u", attempt);
                vTaskDelete(NULL);
            }
            ESP_LOGW(TAG, "Wi-Fi startup attempt=%u/%u failed; retry in %lu ms",
                    attempt, max_start_attempts, (unsigned long)retry_ms);
            vTaskDelay(pdMS_TO_TICKS(retry_ms));
            retry_ms = next_backoff(retry_ms);
        }
        ESP_LOGE(TAG, "Wi-Fi startup retries exhausted; local operation continues");
    } else if (s_provisioning_requested) {
        for (unsigned attempt = 1; attempt <= max_start_attempts; attempt++) {
            if (ble_mesh_handler_init()) {
                for (unsigned wait_step = 0; wait_step < 20; wait_step++) {
                    if (ble_mesh_handler_is_ready()) {
                        xEventGroupSetBits(s_state_events, STATE_BLE_READY);
                        ESP_LOGI(TAG, "BLE provisioning stack callback ready on attempt=%u",
                                attempt);
                        vTaskDelete(NULL);
                    }
                    vTaskDelay(pdMS_TO_TICKS(100));
                }
                ESP_LOGW(TAG, "BLE API accepted startup but readiness was not confirmed");
            }
            ESP_LOGW(TAG, "BLE startup attempt=%u/%u failed; retry in %lu ms",
                    attempt, max_start_attempts, (unsigned long)retry_ms);
            vTaskDelay(pdMS_TO_TICKS(retry_ms));
            retry_ms = next_backoff(retry_ms);
        }
        ESP_LOGE(TAG, "BLE startup retries exhausted; local operation continues");
    }
    vTaskDelete(NULL);
}

static void log_final_gpio_map(void)
{
    ESP_LOGI(TAG, "GPIO MAP relay=%d(active=%d inactive=%d) OLED SDA=%d SCL=%d",
            BOARD_RELAY_GPIO, BOARD_RELAY_ACTIVE_LEVEL,
            BOARD_RELAY_ACTIVE_LEVEL == 0 ? 1 : 0,
            BOARD_OLED_SDA_GPIO, BOARD_OLED_SCL_GPIO);
    ESP_LOGI(TAG, "GPIO MAP RC522 CS=%d MOSI=%d SCK=%d MISO=%d RST=%d IRQ=unused",
            BOARD_RC522_CS_GPIO, BOARD_RC522_MOSI_GPIO, BOARD_RC522_SCK_GPIO,
            BOARD_RC522_MISO_GPIO, BOARD_RC522_RST_GPIO);
    ESP_LOGI(TAG, "GPIO MAP TZM1026 TOUCH=%d ESP_TX=%d->module_RX ESP_RX=%d<-module_TX baud=%d",
            BOARD_TZM_TOUCH_OUT_GPIO, BOARD_TZM_ESP_TX_GPIO,
            BOARD_TZM_ESP_RX_GPIO, BOARD_TZM_BAUD_RATE);
    ESP_LOGI(TAG, "GPIO MAP enrollment RFID_BOOT=%d(active_low) FP_BUTTON=%d(active_high hold_ms=3000)",
            BOARD_ENROLL_BUTTON_GPIO, BOARD_FP_ENROLL_BUTTON_GPIO);
}

void app_main(void)
{
    /* First application action: establish the relay's configured inactive latch
     * before OLED, storage, readers, BLE, or Wi-Fi initialization. */
    s_relay_ready = relay_init(BOARD_RELAY_GPIO, BOARD_RELAY_ACTIVE_LEVEL,
            BOARD_RELAY_RELEASE_DELAY_MS, LOCAL_TASK_CORE);
    if (!s_relay_ready) relay_force_off();

    ESP_LOGI(TAG, "boot phase=local_init ESP-IDF=%s", esp_get_idf_version());
    log_final_gpio_map();
    ESP_LOGI(TAG, "task plan: dual-core=%d local_core=%d relay_prio=%d access_prio=%d reader_prio=%d network=unbound; BT/controller configured core0",
            CONFIG_FREERTOS_NUMBER_OF_CORES, LOCAL_TASK_CORE, RELAY_TASK_PRIORITY,
            ACCESS_TASK_PRIORITY, READER_TASK_PRIORITY);

    s_state_events = xEventGroupCreate();
    s_credential_queue = xQueueCreate(CREDENTIAL_QUEUE_LENGTH, sizeof(credential_event_t));
    s_rfid_decision_queue = xQueueCreate(RFID_DECISION_QUEUE_LENGTH,
            sizeof(rfid_decision_message_t));
    s_gateway_queue = xQueueCreate(GATEWAY_QUEUE_LENGTH, sizeof(gateway_event_t));
    s_fp_ui_queue = xQueueCreate(FP_UI_QUEUE_LENGTH,
            sizeof(fingerprint_ui_message_t));
    s_credential_store_mutex = xSemaphoreCreateMutex();
    s_access_mode_mutex = xSemaphoreCreateMutex();
    if (s_state_events == NULL || s_credential_queue == NULL ||
            s_rfid_decision_queue == NULL || s_gateway_queue == NULL ||
            s_fp_ui_queue == NULL || s_credential_store_mutex == NULL ||
            s_access_mode_mutex == NULL) {
        ESP_LOGE(TAG, "runtime primitive allocation failed; relay forced OFF");
        relay_force_off();
        return;
    }

    bool nvs_ready = nvs_config_init();
    s_enroll_button_ready = configure_enroll_button();
    s_fp_enroll_button_ready = configure_fp_enroll_button();
    bool config_loaded = nvs_ready && nvs_config_load(&s_config);
    if (!config_loaded) {
        memset(&s_config, 0, sizeof(s_config));
        ESP_LOGW(TAG, "provisioned network configuration absent; BLE setup will be requested when NVS is usable");
    }
    s_provisioned = nvs_ready && s_config.provisioned != 0;
    s_provisioning_requested = nvs_ready && !s_provisioned;
    bool credential_store_ready = false;
    credential_store_namespace_state_t credential_namespace = nvs_ready
            ? credential_store_namespace_state()
            : CREDENTIAL_STORE_NAMESPACE_ERROR;
    if (credential_namespace == CREDENTIAL_STORE_NAMESPACE_PRESENT) {
        credential_store_ready = credential_store_load(&s_credential_store);
    } else if (credential_namespace == CREDENTIAL_STORE_NAMESPACE_ABSENT &&
            startup_bootstrap_hold_completed()) {
        credential_store_ready = credential_store_bootstrap(&s_credential_store);
    }
    if (!credential_store_ready) {
        ESP_LOGE(TAG, "credential key/allowlist unavailable; all credentials denied locally");
    }

    if (xTaskCreatePinnedToCore(access_ui_task, "access_ui", 6144, NULL,
            ACCESS_TASK_PRIORITY, NULL, LOCAL_TASK_CORE) != pdPASS) {
        ESP_LOGE(TAG, "access/UI task creation failed; relay forced OFF");
        relay_force_off();
    }
    if (xTaskCreatePinnedToCore(rfid_task, "rfid", 4096, NULL,
            READER_TASK_PRIORITY, NULL, LOCAL_TASK_CORE) != pdPASS) {
        ESP_LOGE(TAG, "RFID task creation failed; other modules continue");
    }
    if (xTaskCreatePinnedToCore(fingerprint_task, "fingerprint", 4096, NULL,
            READER_TASK_PRIORITY, NULL, LOCAL_TASK_CORE) != pdPASS) {
        ESP_LOGE(TAG, "fingerprint task creation failed; other modules continue");
    }
    if (xTaskCreatePinnedToCore(gateway_upload_task, "gateway_upload", 5120, NULL,
            GATEWAY_TASK_PRIORITY, NULL, NETWORK_TASK_CORE) != pdPASS) {
        ESP_LOGE(TAG, "gateway uploader unavailable; local modules continue");
    }
    if ((s_provisioned || s_provisioning_requested) &&
            xTaskCreatePinnedToCore(network_supervisor_task, "network_supervisor",
                    4096, NULL, NETWORK_TASK_PRIORITY, NULL,
                    NETWORK_TASK_CORE) != pdPASS) {
        ESP_LOGE(TAG, "network supervisor unavailable; local modules continue");
    }
    ESP_LOGI(TAG, "boot phase=local_tasks_started network_required_for_local=false");
}
