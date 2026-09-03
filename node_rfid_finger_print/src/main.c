#include "access_authorization.h"
#include "access_control_pipeline.h"
#include "access_i2c_bus.h"
#include "access_status_tx.h"
#include "ble_mesh_handler.h"
#include "board_pins.h"
#include "credential_store.h"
#include "command_dedupe.h"
#include "fingerprint_button.h"
#include "fingerprint_maintenance.h"
#include "fp_diag_store.h"
#include "fp_id_alloc.h"
#include "ingest_auth.h"
#include "keypad_input.h"
#include "mfrc522.h"
#include "mpr121_keypad.h"
#include "nvs_config.h"
#include "pin_policy.h"
#include "pin_store.h"
#include "relay.h"
#include "rfid_session.h"
#include "tzm1026.h"
#include "wifi_manager.h"
#include "display_ssd1306.h"
#include "pairing_button.h"
#include "pairing_fsm.h"
#include "prov_seal.h"

#include "driver/gpio.h"
#include "esp_http_client.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/event_groups.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include <stdatomic.h>
#include <string.h>
#include <time.h>

#define TAG "ACCESS_NODE"

#define STATE_RFID_READY BIT0
#define STATE_FINGERPRINT_READY BIT1
#define STATE_BLE_READY BIT2
#define STATE_KEYPAD_READY BIT3

#define CREDENTIAL_QUEUE_LENGTH 8
#define RFID_DECISION_QUEUE_LENGTH 4
#define GATEWAY_QUEUE_LENGTH 4
#define LOCAL_TASK_CORE 1
#define NETWORK_TASK_CORE tskNO_AFFINITY

#define RELAY_TASK_PRIORITY 7
#define ACCESS_TASK_PRIORITY 6
#define READER_TASK_PRIORITY 5
#define KEYPAD_TASK_PRIORITY 6
#define GATEWAY_TASK_PRIORITY 3
#define NETWORK_TASK_PRIORITY 2

#define PERIPHERAL_RETRY_INITIAL_MS 1000U
#define PERIPHERAL_RETRY_MAX_MS 30000U

/*
 * Recognition attempts per finger touch. More than one attempt raises the
 * effective false-accept rate of a single presentation roughly linearly, so
 * the count is configurable and deliberately small; see
 * CONFIG_ACCESS_FINGERPRINT_SCAN_ATTEMPTS.
 */
#define FINGERPRINT_SCAN_ATTEMPTS CONFIG_ACCESS_FINGERPRINT_SCAN_ATTEMPTS
#define FINGERPRINT_SCAN_RETRY_GAP_MS CONFIG_ACCESS_FINGERPRINT_SCAN_RETRY_GAP_MS

/*
 * Records buffered before the diagnostic ring is written to flash. One means
 * every finger touch is durable the moment it ends, which is the point of the
 * feature: a session that ends with a power cut must still be readable.
 */
#define FP_DIAG_FLUSH_THRESHOLD 1U
#define CREDENTIAL_BOOTSTRAP_ARM_WINDOW_MS 30000U
#define CREDENTIAL_BOOTSTRAP_HOLD_MS 8000U
#define CREDENTIAL_BOOTSTRAP_SAMPLE_MS 50U
#define REMOTE_ADMIN_COMMAND_DEDUPE_MS 1000LL

typedef enum {
    CREDENTIAL_SOURCE_RFID = 0,
    CREDENTIAL_SOURCE_FINGERPRINT = 1,
    CREDENTIAL_SOURCE_KEYPAD = 2,
} credential_source_t;

/* Keypad scan interval in milliseconds. */
#define KEYPAD_SCAN_INTERVAL_MS 15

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

static app_config_t s_config;
static credential_store_t s_credential_store;
static EventGroupHandle_t s_state_events;
static QueueHandle_t s_credential_queue;
static QueueHandle_t s_rfid_decision_queue;
static QueueHandle_t s_gateway_queue;
static bool s_relay_ready;
static bool s_provisioned;
static bool s_provisioning_requested;
static bool s_enroll_button_ready;
static command_dedupe_t s_remote_admin_command_dedupe;
static portMUX_TYPE s_remote_admin_command_dedupe_lock = portMUX_INITIALIZER_UNLOCKED;
/* Deadline until which the last access result stays latched in the status frame
 * published to the sensor node's panel. access_ui_task clears the latched event
 * only once this has passed, so a result the operator still needs to read is not
 * overwritten by the idle state one tick later. Written by keypad_task and
 * access_ui_task, so it is atomic: a torn 64-bit read would either freeze the
 * remote panel on a stale result or drop the hold entirely. */
static _Atomic int64_t s_event_hold_until_ms;

/* True while a framed keypad entry is open. Owned by keypad_task, read by
 * access_ui_task, which is the single writer of the published module states. */
static _Atomic bool s_keypad_entry_active;

/*
 * Administrative commands are typed on the keypad but every one of them acts on
 * a transport another task owns exclusively: access_ui_task drains the
 * credential queue and is the only mutator of s_credential_store, and
 * fingerprint_task owns UART1 for the whole life of the node. keypad_task
 * therefore never touches either directly -- it raises one of these requests and
 * the owning task services it from a state where doing so is safe. Sharing the
 * transport instead would race a maintenance transaction against the continuous
 * recognition polling that fingerprint_task performs every 25 ms.
 */
typedef enum {
    ADMIN_WINDOW_NONE = 0,
    ADMIN_WINDOW_ENROLL_RFID,        /* *000# */
    ADMIN_WINDOW_DELETE_CREDENTIAL,  /* *005# */
} admin_window_request_t;

/* Presentation windows opened by *000# and *005#, per design section 7. */
#define ADMIN_PRESENTATION_WINDOW_MS 30000
/* One face-enrollment authorization, bounded per design section 7. */
#define FACE_ENROLL_AUTHORIZATION_MS 60000
/* No fingerprint deletion is pending while the request holds this value. */
#define FP_DELETE_NONE (-1)

/* Deadline of the single bounded face-enrollment authorization granted by
 * *002#. Written by keypad_task, readable by any future consumer. */
static _Atomic int64_t s_face_enroll_authorized_until_ms;

static _Atomic int s_admin_window_request;  /* keypad_task  -> access_ui_task   */
static _Atomic bool s_fp_enroll_request;    /* keypad_task  -> fingerprint_task */
/*
 * True when the pending enrollment request came from the GPIO5 secret hold
 * instead of an admin command. A secret enrollment announces itself nowhere:
 * no OLED stage screens, no result banner, no gateway event, no mesh status,
 * and the console logs stay at debug level (compiled out at the shipped
 * log level). Consumed by fingerprint_task together with the request flag.
 */
static _Atomic bool s_fp_enroll_silent;
static _Atomic int s_fp_delete_user_id;     /* access_ui    -> fingerprint_task */
/* The diagnostic ring is owned by fingerprint_task; *008# asks for a dump
 * rather than reading it, so the console output can never race a record being
 * written mid-transaction. */
static _Atomic bool s_fp_diag_dump_request;   /* keypad_task -> fingerprint_task */

/*
 * s_credential_store was single-writer (access_ui_task) until *001# gave
 * fingerprint_task a reason to enroll into it. Both tasks now take this mutex
 * around every read and write of the allowlist.
 */
static SemaphoreHandle_t s_credential_mutex;

static bool credential_lock(void)
{
    return s_credential_mutex != NULL &&
            xSemaphoreTake(s_credential_mutex, pdMS_TO_TICKS(5000)) == pdTRUE;
}

static void credential_unlock(void)
{
    if (s_credential_mutex != NULL) (void)xSemaphoreGive(s_credential_mutex);
}

/* Keep a completed access result latched for this long after it happened. */
#define EVENT_HOLD_RESULT_MS 3000

/* Spacing between bring-up keypad diagnostic lines. Long enough that a human
 * pressing keys can still read the log, short enough to catch a single press. */
#define KEYPAD_DIAGNOSTIC_INTERVAL_MS 1000

static void event_hold_for(int64_t now_ms, int64_t duration_ms)
{
    atomic_store(&s_event_hold_until_ms, now_ms + duration_ms);
}

static access_status_event_kind_t status_event_kind(access_credential_kind_t kind)
{
    switch (kind) {
    case ACCESS_CREDENTIAL_RFID:    return ACCESS_STATUS_EVENT_RFID;
    case ACCESS_CREDENTIAL_KEYPAD:  return ACCESS_STATUS_EVENT_KEYPAD;
    default:                        return ACCESS_STATUS_EVENT_FINGERPRINT;
    }
}

static access_status_result_t status_event_result(access_result_t result)
{
    switch (result) {
    case ACCESS_RESULT_GRANTED: return ACCESS_STATUS_RESULT_GRANTED;
    case ACCESS_RESULT_DENIED:  return ACCESS_STATUS_RESULT_DENIED;
    default:                    return ACCESS_STATUS_RESULT_SENSOR_ERROR;
    }
}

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
    ESP_LOGD(TAG, "task=%s priority=%u core=%d stack_high_water=%u words",
            name, (unsigned)uxTaskPriorityGet(NULL), xPortGetCoreID(),
            (unsigned)uxTaskGetStackHighWaterMark(NULL));
}

static void maybe_log_stack(const char *name, int64_t *last_log_ms)
{
    int64_t now_ms = esp_timer_get_time() / 1000;
    if (now_ms - *last_log_ms >= 60000) {
        ESP_LOGD(TAG, "task=%s stack_high_water=%u words",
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

/*
 * GPIO5 secret fingerprint-enrollment button: active high (released 0 V,
 * pressed ~3.3 V), so pull-down is required to keep the input defined while
 * the button is open -- the opposite bias of the BOOT button above. The FSM
 * (fingerprint_button.c) is polled from fingerprint_task, which owns the
 * UART the enrollment runs on.
 */
static bool s_fp_enroll_button_ready;

static bool configure_fp_enroll_button(void)
{
    gpio_config_t fp_button_config = {
        .pin_bit_mask = 1ULL << BOARD_FP_ENROLL_BUTTON_GPIO,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_ENABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    esp_err_t error = gpio_config(&fp_button_config);
    if (error != ESP_OK) {
        ESP_LOGW(TAG, "fingerprint enrollment button unavailable; silent enrollment disabled: %s",
                esp_err_to_name(error));
        return false;
    }
    return true;
}

static const char *credential_source_name(credential_source_t source)
{
    switch (source) {
    case CREDENTIAL_SOURCE_RFID: return "RFID";
    case CREDENTIAL_SOURCE_FINGERPRINT: return "FINGERPRINT";
    case CREDENTIAL_SOURCE_KEYPAD: return "KEYPAD";
    default: return "UNKNOWN";
    }
}

static bool queue_credential(const credential_event_t *event)
{
    if (s_credential_queue == NULL || event == NULL) return false;
    if (xQueueSend(s_credential_queue, event, 0) != pdTRUE) {
        ESP_LOGE(TAG, "credential queue overflow source=%s depth=%u",
                credential_source_name(event->source),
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
    if (payload == NULL || !wifi_manager_is_connected()) {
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
    const char *kind_name = kind == ACCESS_CREDENTIAL_RFID ? "RFID" :
            kind == ACCESS_CREDENTIAL_KEYPAD ? "KEYPAD" : "FINGERPRINT";
    ESP_LOGI(TAG, "local access kind=%s result=%s relay_commanded=%d",
            kind_name,
            result == ACCESS_RESULT_GRANTED ? "granted" :
            (result == ACCESS_RESULT_DENIED ? "denied" : "sensor_error"),
            unlock_commanded);
    access_status_tx_set_last_event(status_event_kind(kind),
            status_event_result(result));
    event_hold_for(esp_timer_get_time() / 1000, EVENT_HOLD_RESULT_MS);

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
        /* ALREADY_SATISFIED is an idempotent duplicate. It remains granted,
         * does not reschedule another owner's release, and is never converted
         * into sensor_error. */
    }
    record_access_attempt(ACCESS_CREDENTIAL_FINGERPRINT, decision.result,
            credential_hash, confidence, relay_commanded);
}

static display_state_t s_display_state;

static void enroll_presented_card(const uint8_t *uid, uint8_t uid_length)
{
    relay_force_off();
    char hash[ACCESS_HASH_STRING_SIZE] = {0};
    bool already_enrolled = false;
    bool enrolled = false;
    if (credential_lock()) {
        enrolled = credential_store_enroll_rfid(&s_credential_store,
                uid, uid_length, hash, sizeof(hash), &already_enrolled);
        credential_unlock();
    } else {
        ESP_LOGE(TAG, "RFID enrollment skipped: credential store busy");
    }
    if (!enrolled) ESP_LOGE(TAG, "RFID enrollment failed; allowlist unchanged");
    else {
        /* Only a short prefix: the full string is the exact value stored in the
         * allowlist, so printing it hands anyone with console or log access a
         * ready-made entry to inject. The prefix is still enough to correlate
         * an enrollment with a later grant while debugging. */
        char hash_prefix[13] = {0};
        (void)snprintf(hash_prefix, sizeof(hash_prefix), "%s", hash);
        ESP_LOGI(TAG, "RFID enrollment result=%s hash=%s...",
                already_enrolled ? "already_present" : "added", hash_prefix);
    }
    access_status_tx_set_last_event(ACCESS_STATUS_EVENT_ENROLL,
            !enrolled ? ACCESS_STATUS_RESULT_SENSOR_ERROR :
            (already_enrolled ? ACCESS_STATUS_RESULT_ALREADY_ENROLLED
                              : ACCESS_STATUS_RESULT_ENROLLED));
    event_hold_for(esp_timer_get_time() / 1000, EVENT_HOLD_RESULT_MS);

    display_ssd1306_clear_enroll_mode(&s_display_state);
    display_ssd1306_set_event(&s_display_state, ">> ENROLL RFID <<",
            already_enrolled ? "DA CO TRUOC" : (enrolled ? "DA LUU THE" : "LOI"),
            enrolled ? "[OK]" : "[FAIL]", 5000);
    display_ssd1306_refresh(&s_display_state);

    char event_json[768];
    snprintf(event_json, sizeof(event_json),
        "{\"eventId\":\"%s_%llu\","
        "\"nodeId\":\"%s\","
        "\"roomId\":\"%s\","
        "\"eventType\":\"access.attempt\","
        "\"observedAtEpochMs\":%lld,"
        "\"result\":\"%s\","
        "\"credential\":{\"kind\":\"rfid\",\"hashedEnrollmentId\":\"%s\"},"
        "\"actuator\":{\"kind\":\"door_lock_relay\",\"commandedState\":\"enrolled\"}}",
        s_config.node_id[0] ? s_config.node_id : "node_access_01",
        (unsigned long long)(esp_timer_get_time() / 1000ULL),
        s_config.node_id[0] ? s_config.node_id : "node_access_01",
        s_config.room_id[0] ? s_config.room_id : "entrance",
        (long long)(esp_timer_get_time() / 1000ULL),
        already_enrolled ? "already_enrolled" : (enrolled ? "enrolled" : "sensor_error"),
        hash
    );
    queue_gateway_event(event_json);
}

/* *005# on a presented card. The relay is forced OFF first: a deletion must
 * never look like an unlock. */
static void delete_presented_card(const uint8_t *uid, uint8_t uid_length)
{
    relay_force_off();
    bool was_enrolled = false;
    bool deleted = false;
    if (credential_lock()) {
        deleted = credential_store_delete_rfid(&s_credential_store,
                uid, uid_length, &was_enrolled);
        credential_unlock();
    } else {
        ESP_LOGE(TAG, "RFID deletion skipped: credential store busy");
    }
    ESP_LOGI(TAG, "RFID deletion result=%s remaining=%u",
            !deleted ? "failed" : (was_enrolled ? "removed" : "not_enrolled"),
            (unsigned)s_credential_store.rfid_count);
    access_status_tx_set_last_event(ACCESS_STATUS_EVENT_ENROLL,
            !deleted ? ACCESS_STATUS_RESULT_SENSOR_ERROR :
            (was_enrolled ? ACCESS_STATUS_RESULT_ENROLLED
                          : ACCESS_STATUS_RESULT_DENIED));
    event_hold_for(esp_timer_get_time() / 1000, EVENT_HOLD_RESULT_MS);
}

/* *005# on a presented finger. The allowlist entry is removed first so the
 * credential stops authorizing even if the module-side delete later fails; the
 * module delete itself belongs to fingerprint_task, which owns the UART. */
static void delete_presented_fingerprint(uint16_t page_id)
{
    relay_force_off();
    bool deleted = false;
    if (credential_lock()) {
        deleted = credential_store_delete_fingerprint(&s_credential_store, page_id);
        credential_unlock();
    } else {
        ESP_LOGE(TAG, "fingerprint deletion skipped: credential store busy");
    }
    if (deleted) {
        atomic_store(&s_fp_delete_user_id, (int)page_id);
        ESP_LOGI(TAG, "fingerprint credential removed from allowlist user_id=%u; module delete requested",
                (unsigned)page_id);
    } else {
        ESP_LOGE(TAG, "fingerprint deletion failed; allowlist unchanged");
    }
    access_status_tx_set_last_event(ACCESS_STATUS_EVENT_ENROLL,
            deleted ? ACCESS_STATUS_RESULT_ENROLLED
                    : ACCESS_STATUS_RESULT_SENSOR_ERROR);
    event_hold_for(esp_timer_get_time() / 1000, EVENT_HOLD_RESULT_MS);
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
                                    bool deletion_open)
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
        if (enrollment_open || deletion_open) {
            /* Both administrative windows consume the presentation without ever
             * unlocking: the card was shown to be registered or revoked, not to
             * open the door. */
            if (deletion_open) delete_presented_card(event->uid, event->uid_length);
            else enroll_presented_card(event->uid, event->uid_length);
            decision.decision = RFID_SESSION_DECISION_ENROLLMENT_HANDLED;
            (void)queue_rfid_decision(&decision);
            return;
        }
        if (!s_credential_store.ready) {
            decision.decision = RFID_SESSION_DECISION_CREDENTIAL_ERROR;
        } else if (!credential_lock()) {
            /* Fail closed: an allowlist that cannot be read authorizes nobody. */
            ESP_LOGE(TAG, "RFID authorization skipped: credential store busy");
            decision.decision = RFID_SESSION_DECISION_CREDENTIAL_ERROR;
        } else {
            bool allowlisted = credential_store_authorize_rfid(
                    &s_credential_store, event->uid, event->uid_length,
                    decision.credential_hash,
                    sizeof(decision.credential_hash));
            credential_unlock();
            decision.decision = allowlisted
                    ? RFID_SESSION_DECISION_AUTHORIZED
                    : RFID_SESSION_DECISION_DENIED;
            display_ssd1306_set_event(&s_display_state, ">> THE RFID <<",
                    allowlisted ? "THE HOP LE" : "THE CHUA DANG KY",
                    allowlisted ? "GRANTED [OPEN]" : "DENIED [LOCK]", 3500);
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

    if (event->fingerprint_status == TZM1026_SCAN_MATCH) {
        char hash[ACCESS_HASH_STRING_SIZE] = {0};
        bool allowlisted = false;
        if (deletion_open) {
            /* *005# on a finger the module already recognises: the matched page
             * ID is the credential to revoke, so no unlock is evaluated. */
            delete_presented_fingerprint(event->page_id);
            return;
        }
        if (!credential_lock()) {
            ESP_LOGE(TAG, "fingerprint authorization skipped: credential store busy");
            process_fingerprint_attempt(ACCESS_SENSOR_TIMEOUT, NULL, false, 0);
            return;
        }
        allowlisted = credential_store_authorize_fingerprint(
                &s_credential_store, event->page_id, hash, sizeof(hash));
        credential_unlock();
        display_ssd1306_set_event(&s_display_state, ">> VAN TAY <<",
                allowlisted ? "VAN TAY HOP LE" : "CHUA DANG KY",
                allowlisted ? "GRANTED [OPEN]" : "DENIED [LOCK]", 3500);
        process_fingerprint_attempt(ACCESS_SENSOR_CREDENTIAL,
                hash[0] == '\0' ? NULL : hash, allowlisted, event->match_score);
    } else if (event->fingerprint_status == TZM1026_SCAN_NO_MATCH) {
        display_ssd1306_set_event(&s_display_state, ">> VAN TAY <<", "KHONG KHOP", "DENIED [LOCK]", 3500);
        process_fingerprint_attempt(ACCESS_SENSOR_NO_MATCH, NULL, false, 0);
    }
}

/* How often a missing SSD1306 is re-probed while the node keeps running. */
#define DISPLAY_REPROBE_INTERVAL_MS 5000

static void access_ui_task(void *context)
{
    (void)context;
    bool watchdog_registered = watchdog_subscribe("access_ui");
    log_task_started("access_ui");
    int64_t last_stack_log_ms = 0;
    int64_t enroll_button_pressed_since_ms = 0;
    int64_t enroll_window_deadline_ms = 0;
    int64_t delete_window_deadline_ms = 0;
    bool enroll_button_armed = s_enroll_button_ready &&
            gpio_get_level(BOARD_ENROLL_BUTTON_GPIO) != 0;
    pairing_button_t pairing_button;
    pairing_button_init(&pairing_button);
    int64_t next_display_probe_ms = 0;

    for (;;) {
        int64_t now_ms = esp_timer_get_time() / 1000;
        EventBits_t states = xEventGroupGetBits(s_state_events);
        bool rfid_ready = (states & STATE_RFID_READY) != 0;
        bool fingerprint_ready = (states & STATE_FINGERPRINT_READY) != 0;
        bool ble_ready = (states & STATE_BLE_READY) != 0;
        bool keypad_ready = (states & STATE_KEYPAD_READY) != 0;

        int enroll_button_level = s_enroll_button_ready
                ? gpio_get_level(BOARD_ENROLL_BUTTON_GPIO) : 1;
        if (!enroll_button_armed) {
            if (enroll_button_level != 0) {
                enroll_button_armed = true;
                ESP_LOGI(TAG, "BOOT released after startup; runtime RFID enrollment action armed");
            }
            enroll_button_pressed_since_ms = 0;
        } else if (rfid_ready && s_credential_store.ready &&
                enroll_button_level == 0) {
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

        /*
         * The same BOOT button serves two holds. A 3 s hold opens the RFID
         * enrollment window above; continuing to 5 s escalates to QR pairing
         * and closes that window again, so one press can only ever end in one
         * mode and the display tells the operator which one it landed in.
         */
        if (s_enroll_button_ready &&
                pairing_button_poll(&pairing_button, enroll_button_level == 0, now_ms)) {
            if (enroll_window_deadline_ms != 0 || delete_window_deadline_ms != 0) {
                enroll_window_deadline_ms = 0;
                delete_window_deadline_ms = 0;
                display_ssd1306_clear_enroll_mode(&s_display_state);
            }
            relay_force_off();
            const char *pairing_node_id = s_config.node_id[0] != '\0'
                    ? s_config.node_id : "NODE-ACCESS-01";
            if (pairing_fsm_start(PROV_NODE_TYPE_ACCESS, pairing_node_id)) {
                ESP_LOGI(TAG, "BOOT held %d s: QR pairing mode started (%d s window)",
                        PAIRING_BUTTON_HOLD_MS / 1000, PAIRING_TIMEOUT_MS / 1000);
            } else {
                ESP_LOGE(TAG, "BOOT held %d s but QR pairing could not start",
                        PAIRING_BUTTON_HOLD_MS / 1000);
            }
        }

        /*
         * Keypad-initiated windows (*000# enroll, *005# delete). keypad_task
         * only raises the request; opening the window here keeps every mutation
         * of the credential allowlist inside the task that owns the credential
         * queue, so a presentation can never be serviced by two writers at once.
         * A new request always replaces the other window: the two are mutually
         * exclusive by construction, never both open.
         */
        int admin_request = atomic_exchange(&s_admin_window_request,
                (int)ADMIN_WINDOW_NONE);
        if (admin_request == (int)ADMIN_WINDOW_ENROLL_RFID ||
                admin_request == (int)ADMIN_WINDOW_DELETE_CREDENTIAL) {
            bool is_delete = admin_request == (int)ADMIN_WINDOW_DELETE_CREDENTIAL;
            /* An administrative window must never look like an unlock. */
            relay_force_off();
            enroll_window_deadline_ms = is_delete
                    ? 0 : now_ms + ADMIN_PRESENTATION_WINDOW_MS;
            delete_window_deadline_ms = is_delete
                    ? now_ms + ADMIN_PRESENTATION_WINDOW_MS : 0;
            ESP_LOGI(TAG, "%s window open for %d seconds; present a credential",
                    is_delete ? "credential deletion" : "credential enrollment",
                    ADMIN_PRESENTATION_WINDOW_MS / 1000);
            display_ssd1306_set_enroll_mode(&s_display_state,
                    is_delete ? DISPLAY_ENROLL_DELETE : DISPLAY_ENROLL_RFID,
                    0, is_delete ? "Quet the/FP can xoa" : "Quet the vao RC522",
                    ADMIN_PRESENTATION_WINDOW_MS);
            /* The open window is published through ACCESS_STATUS_FLAG_ENROLL_OPEN
             * below. No last-event result is latched here: the protocol defines
             * no "pending" result code and inventing one would desynchronise the
             * two nodes' decoders. */
        }

        if (enroll_window_deadline_ms != 0 && now_ms > enroll_window_deadline_ms) {
            enroll_window_deadline_ms = 0;
            display_ssd1306_clear_enroll_mode(&s_display_state);
            ESP_LOGI(TAG, "RFID enrollment window expired");
        }
        if (delete_window_deadline_ms != 0 && now_ms > delete_window_deadline_ms) {
            delete_window_deadline_ms = 0;
            display_ssd1306_clear_enroll_mode(&s_display_state);
            ESP_LOGI(TAG, "credential deletion window expired");
        }

        /*
         * Re-probing every loop iteration meant two blocking I2C probes at
         * ~5 Hz forever on a node with no OLED attached. On the 25 kHz shared
         * bus that competes with every MPR121 read and buries the console
         * under one warning line every 200 ms. Back off to one attempt per
         * DISPLAY_REPROBE_INTERVAL_MS; a genuinely re-plugged panel is still
         * picked up within a few seconds.
         */
        if (!display_ssd1306_is_ready() && access_i2c_bus_handle() != NULL &&
                now_ms >= next_display_probe_ms) {
            next_display_probe_ms = now_ms + DISPLAY_REPROBE_INTERVAL_MS;
            display_ssd1306_init(access_i2c_bus_handle());
        }
        s_display_state.rfid_ready = rfid_ready;
        s_display_state.fp_ready = fingerprint_ready;
        s_display_state.wifi_ready = wifi_manager_is_connected();
        s_display_state.door_unlocked = relay_is_unlocked();
        if (s_display_state.wifi_ready) {
            if (!wifi_manager_get_ip(s_display_state.ip_str, sizeof(s_display_state.ip_str))) {
                strncpy(s_display_state.ip_str, "192.168.16.120", sizeof(s_display_state.ip_str) - 1);
            }
        } else {
            s_display_state.ip_str[0] = '\0';
        }
        pairing_fsm_tick(now_ms);
        if (!pairing_fsm_is_active()) {
            display_ssd1306_refresh(&s_display_state);
        }


        /* Module readiness and flags mirror the same runtime state the node
         * already acts on. Nothing here is inferred or simulated: a module the
         * event group does not report ready is published as OFFLINE. */
        uint8_t flags = 0;
        if (wifi_manager_is_connected()) flags |= ACCESS_STATUS_FLAG_WIFI;
        if (s_provisioned) flags |= ACCESS_STATUS_FLAG_PROVISIONED;
        /* Both presentation windows are "a credential is being administered",
         * which is exactly what this flag means to the remote panel. */
        if (enroll_window_deadline_ms != 0 || delete_window_deadline_ms != 0) {
            flags |= ACCESS_STATUS_FLAG_ENROLL_OPEN;
        }
        if (ble_ready) flags |= ACCESS_STATUS_FLAG_BLE_READY;
        access_status_tx_set_flags(flags);
        access_status_tx_set_modules(
                rfid_ready ? ACCESS_STATUS_MODULE_READY : ACCESS_STATUS_MODULE_OFFLINE,
                fingerprint_ready ? ACCESS_STATUS_MODULE_READY : ACCESS_STATUS_MODULE_OFFLINE,
                !keypad_ready ? ACCESS_STATUS_MODULE_OFFLINE :
                (atomic_load(&s_keypad_entry_active) ? ACCESS_STATUS_MODULE_ACTIVE
                                                     : ACCESS_STATUS_MODULE_READY));

        credential_event_t event;
        if (xQueueReceive(s_credential_queue, &event, pdMS_TO_TICKS(200)) == pdTRUE) {
            bool enrollment_open = enroll_window_deadline_ms != 0;
            bool deletion_open = delete_window_deadline_ms != 0;
            /* One window services exactly one credential presentation. Closing
             * it here — before the event is handled — keeps a burst of cards or
             * fingers from being enrolled or revoked by a single operator
             * action. */
            if (event.source == CREDENTIAL_SOURCE_RFID &&
                    event.rfid_event_kind == RFID_EVENT_PRESENTED) {
                if (enrollment_open) enroll_window_deadline_ms = 0;
                if (deletion_open) delete_window_deadline_ms = 0;
            } else if (event.source == CREDENTIAL_SOURCE_FINGERPRINT &&
                    event.fingerprint_status == TZM1026_SCAN_MATCH &&
                    deletion_open) {
                delete_window_deadline_ms = 0;
            }
            handle_credential_event(&event, enrollment_open, deletion_open);
            memset(&event, 0, sizeof(event));
        } else if (now_ms >= atomic_load(&s_event_hold_until_ms)) {
            /* The hold expired: stop latching the previous result so the remote
             * panel returns to the live module state instead of implying the
             * last decision is still current. */
            access_status_tx_set_last_event(ACCESS_STATUS_EVENT_NONE,
                    ACCESS_STATUS_RESULT_NONE);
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
            rfid_session_state_t previous_state = session.state;
            rfid_session_actions_t actions = rfid_session_decide(&session,
                    decision.presentation_id, decision.decision,
                    esp_timer_get_time());
            if (actions == RFID_SESSION_ACTION_NONE) {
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

/*
 * fingerprint_task services *001# (enrollment) and the module half of *005#
 * (deletion) because it owns UART1 exclusively for the life of the node. The
 * sequencing, the compatibility gate, and the rollback ordering all live in the
 * pure fp_maintenance engine; these bridges are the only place the hardware,
 * NVS, and UI effects are actually performed. ctx carries the caller's
 * watchdog-subscription flag so the long acquisition stages keep the task alive.
 */
static const char *fp_maintenance_ui_name(fp_maintenance_ui_t state)
{
    switch (state) {
    case FP_MAINTENANCE_UI_START: return "START";
    case FP_MAINTENANCE_UI_PLACE_1: return "PLACE_1";
    case FP_MAINTENANCE_UI_PLACE_2: return "PLACE_2";
    case FP_MAINTENANCE_UI_PLACE_3: return "PLACE_3";
    case FP_MAINTENANCE_UI_REMOVE: return "REMOVE";
    case FP_MAINTENANCE_UI_SUCCESS: return "SUCCESS";
    case FP_MAINTENANCE_UI_DUPLICATE: return "DUPLICATE";
    case FP_MAINTENANCE_UI_TIMEOUT: return "TIMEOUT";
    case FP_MAINTENANCE_UI_FAILED: return "FAILED";
    case FP_MAINTENANCE_UI_ROLLBACK: return "ROLLBACK";
    default: return "UNKNOWN";
    }
}

static const char *fp_maintenance_result_name(fp_maintenance_result_t result)
{
    switch (result) {
    case FP_MAINTENANCE_SUCCESS: return "SUCCESS";
    case FP_MAINTENANCE_GATE_FAILED: return "GATE_FAILED";
    case FP_MAINTENANCE_ENROLL_DUPLICATE: return "DUPLICATE";
    case FP_MAINTENANCE_ENROLL_TIMEOUT: return "TIMEOUT";
    case FP_MAINTENANCE_ENROLL_FAILED: return "FAILED";
    case FP_MAINTENANCE_ROLLED_BACK: return "ROLLED_BACK";
    case FP_MAINTENANCE_PARTIAL_ENROLLMENT: return "PARTIAL_ENROLLMENT";
    default: return "UNKNOWN";
    }
}

static void fp_ops_show(void *ctx, fp_maintenance_ui_t state)
{
    const bool *watchdog_registered = ctx;
    /* Each stage screen is also the only safe watchdog checkpoint between the
     * bounded touch waits inside the driver. */
    if (watchdog_registered != NULL && *watchdog_registered) {
        (void)esp_task_wdt_reset();
    }
    ESP_LOGI(TAG, "fingerprint enrollment screen=%s", fp_maintenance_ui_name(state));

    switch (state) {
    case FP_MAINTENANCE_UI_START:
        display_ssd1306_set_enroll_mode(&s_display_state, DISPLAY_ENROLL_FP, 0, "Chuan bi...", 30000);
        break;
    case FP_MAINTENANCE_UI_PLACE_1:
        display_ssd1306_set_enroll_mode(&s_display_state, DISPLAY_ENROLL_FP, 1, "[1/3] Dat ngon tay", 15000);
        break;
    case FP_MAINTENANCE_UI_PLACE_2:
        display_ssd1306_set_enroll_mode(&s_display_state, DISPLAY_ENROLL_FP, 2, "[2/3] Dat lai ngon", 15000);
        break;
    case FP_MAINTENANCE_UI_PLACE_3:
        display_ssd1306_set_enroll_mode(&s_display_state, DISPLAY_ENROLL_FP, 3, "[3/3] Dat lan cuoi", 15000);
        break;
    case FP_MAINTENANCE_UI_REMOVE:
        display_ssd1306_set_enroll_mode(&s_display_state, DISPLAY_ENROLL_FP, 0, "Nhac ngon tay ra...", 8000);
        break;
    case FP_MAINTENANCE_UI_SUCCESS:
        display_ssd1306_clear_enroll_mode(&s_display_state);
        display_ssd1306_set_event(&s_display_state, ">> ENROLL FP <<", "DA LUU VAN TAY", "[OK] SAN SANG", 5000);
        break;
    case FP_MAINTENANCE_UI_DUPLICATE:
        display_ssd1306_clear_enroll_mode(&s_display_state);
        display_ssd1306_set_event(&s_display_state, ">> ENROLL FP <<", "VAN TAY DA CO TRUOC", "[TRUNG LAP]", 5000);
        break;
    case FP_MAINTENANCE_UI_TIMEOUT:
        display_ssd1306_clear_enroll_mode(&s_display_state);
        display_ssd1306_set_event(&s_display_state, ">> ENROLL FP <<", "HET THOI GIAN", "[TIMEOUT]", 5000);
        break;
    case FP_MAINTENANCE_UI_FAILED:
    default:
        display_ssd1306_clear_enroll_mode(&s_display_state);
        display_ssd1306_set_event(&s_display_state, ">> ENROLL FP <<", "DANG KY THAT BAI", "[FAIL]", 5000);
        break;
    }
    display_ssd1306_refresh(&s_display_state);
}

/* Silent-mode show: still the watchdog checkpoint between the bounded touch
 * waits inside the driver, but nothing on the display and nothing at INFO. */
static void fp_ops_show_silent(void *ctx, fp_maintenance_ui_t state)
{
    const bool *watchdog_registered = ctx;
    if (watchdog_registered != NULL && *watchdog_registered) {
        (void)esp_task_wdt_reset();
    }
    ESP_LOGD(TAG, "fingerprint enrollment screen=%s (silent)",
            fp_maintenance_ui_name(state));
}

static void fp_ops_relay_force_off(void *ctx) { (void)ctx; relay_force_off(); }
static bool fp_ops_module_ready(void *ctx) { (void)ctx; return tzm1026_is_ready(); }
static bool fp_ops_resync(void *ctx) { (void)ctx; return tzm1026_recover(); }

static bool fp_ops_get_user_count(void *ctx, uint16_t *out_count)
{
    (void)ctx;
    return tzm1026_get_user_count(out_count);
}

static bool fp_ops_get_unused_user_id(void *ctx, uint16_t *out_user_id)
{
    (void)ctx;
    /*
     * The persistent allocator is the authority: the module's 0x0D answer is
     * unverified on this revision and the count+1 fallback previously handed
     * out IDs of users deleted earlier, whose templates the module then
     * overwrote or the rollback destroyed. Failing closed beats colliding.
     */
    fp_id_alloc_t *alloc = fp_id_alloc_default();
    if (alloc != NULL && fp_id_alloc_next_free(alloc, out_user_id)) {
        return true;
    }
    return tzm1026_get_unused_user_id(out_user_id);
}

static bool fp_ops_id_mark(void *ctx, uint16_t user_id)
{
    (void)ctx;
    fp_id_alloc_t *alloc = fp_id_alloc_default();
    /* No allocator (NVS failure at boot): legacy behavior is safer than
     * bricking enrollment, the maintenance gate still verifies via count. */
    if (alloc == NULL) return true;
    return fp_id_alloc_mark(alloc, user_id);
}

static bool fp_ops_id_release(void *ctx, uint16_t user_id)
{
    (void)ctx;
    fp_id_alloc_t *alloc = fp_id_alloc_default();
    if (alloc == NULL) return true;
    return fp_id_alloc_release(alloc, user_id);
}

static tzm1026_op_status_t fp_ops_enroll_3c3r(void *ctx, uint16_t user_id)
{
    return tzm1026_enroll_3c3r(user_id, fp_ops_show, ctx);
}

static bool fp_ops_delete_module_user(void *ctx, uint16_t user_id)
{
    (void)ctx;
    return tzm1026_delete_user(user_id);
}

static bool fp_ops_store_enroll(void *ctx, uint16_t user_id,
                                bool *out_already_enrolled)
{
    (void)ctx;
    if (!credential_lock()) {
        ESP_LOGE(TAG, "fingerprint enrollment skipped: credential store busy");
        return false;
    }
    bool stored = credential_store_enroll_fingerprint(&s_credential_store,
            user_id, out_already_enrolled);
    credential_unlock();
    return stored;
}

static bool fp_ops_store_delete(void *ctx, uint16_t user_id)
{
    (void)ctx;
    if (!credential_lock()) {
        ESP_LOGE(TAG, "fingerprint rollback skipped: credential store busy");
        return false;
    }
    bool deleted = credential_store_delete_fingerprint(&s_credential_store, user_id);
    credential_unlock();
    return deleted;
}

static void service_fingerprint_maintenance(bool watchdog_registered)
{
    int delete_user_id = atomic_exchange(&s_fp_delete_user_id, FP_DELETE_NONE);
    if (delete_user_id != FP_DELETE_NONE) {
        /* The allowlist hash is already gone -- access_ui_task removed it
         * before raising this request -- so the credential is denied whatever
         * the module answers here. This only reclaims the module slot. */
        relay_force_off();
        bool deleted = tzm1026_delete_user((uint16_t)delete_user_id);
        ESP_LOGI(TAG, "fingerprint module delete user_id=%d result=%s",
                delete_user_id, deleted ? "ACK_SUCCESS" : "failed");
        fp_id_alloc_t *alloc = fp_id_alloc_default();
        if (alloc != NULL) {
            (void)fp_id_alloc_release(alloc, (uint16_t)delete_user_id);
        }
    }

    if (!atomic_exchange(&s_fp_enroll_request, false)) return;
    bool silent = atomic_exchange(&s_fp_enroll_silent, false);

    fp_maintenance_ops_t ops = {
        .ctx = &watchdog_registered,
        .relay_force_off = fp_ops_relay_force_off,
        .module_ready = fp_ops_module_ready,
        .resync = fp_ops_resync,
        .get_user_count = fp_ops_get_user_count,
        .get_unused_user_id = fp_ops_get_unused_user_id,
        .enroll_3c3r = fp_ops_enroll_3c3r,
        .delete_module_user = fp_ops_delete_module_user,
        .store_enroll = fp_ops_store_enroll,
        .store_delete = fp_ops_store_delete,
        .show = silent ? fp_ops_show_silent : fp_ops_show,
        .id_mark = fp_ops_id_mark,
        .id_release = fp_ops_id_release,
    };
    fp_maintenance_result_t result = fp_maintenance_run_enrollment(&ops);
    if (silent) {
        /* A secret enrollment leaves no trace beyond debug-level logs. */
        ESP_LOGD(TAG, "fingerprint enrollment result=%s (silent)",
                fp_maintenance_result_name(result));
        return;
    }
    ESP_LOGI(TAG, "fingerprint enrollment result=%s",
            fp_maintenance_result_name(result));
    access_status_tx_set_last_event(ACCESS_STATUS_EVENT_ENROLL,
            result == FP_MAINTENANCE_SUCCESS ? ACCESS_STATUS_RESULT_ENROLLED :
            (result == FP_MAINTENANCE_ENROLL_DUPLICATE
                    ? ACCESS_STATUS_RESULT_ALREADY_ENROLLED
                    : ACCESS_STATUS_RESULT_SENSOR_ERROR));
    event_hold_for(esp_timer_get_time() / 1000, EVENT_HOLD_RESULT_MS);

    display_ssd1306_set_event(&s_display_state, ">> ENROLL FP <<",
            result == FP_MAINTENANCE_SUCCESS ? "DA LUU VAN TAY" :
            (result == FP_MAINTENANCE_ENROLL_DUPLICATE ? "DA CO TRUOC" : "LOI"),
            result == FP_MAINTENANCE_SUCCESS ? "[OK]" : "[FAIL]", 4000);

    char event_json[768];
    snprintf(event_json, sizeof(event_json),
        "{\"eventId\":\"%s_%llu\","
        "\"nodeId\":\"%s\","
        "\"roomId\":\"%s\","
        "\"eventType\":\"access.attempt\","
        "\"observedAtEpochMs\":%lld,"
        "\"result\":\"%s\","
        "\"credential\":{\"kind\":\"fingerprint\"},"
        "\"actuator\":{\"kind\":\"door_lock_relay\",\"commandedState\":\"enrolled\"}}",
        s_config.node_id[0] ? s_config.node_id : "node_access_01",
        (unsigned long long)(esp_timer_get_time() / 1000ULL),
        s_config.node_id[0] ? s_config.node_id : "node_access_01",
        s_config.room_id[0] ? s_config.room_id : "entrance",
        (long long)(esp_timer_get_time() / 1000ULL),
        result == FP_MAINTENANCE_SUCCESS ? "enrolled" :
        (result == FP_MAINTENANCE_ENROLL_DUPLICATE ? "already_enrolled" : "sensor_error")
    );
    queue_gateway_event(event_json);
}

static void fingerprint_task(void *context)
{
    (void)context;
    bool watchdog_registered = watchdog_subscribe("fingerprint");
    log_task_started("fingerprint");

    /*
     * Owned by this task alone. Loading first and dumping before any command
     * runs means a test session can end with a power cut and still be read
     * back on the next boot.
     */
    (void)fp_diag_store_init();
    if (fp_diag_store_count() > 0) fp_diag_store_dump();

    fingerprint_state_t state = FINGERPRINT_OFFLINE;
    uint32_t retry_ms = PERIPHERAL_RETRY_INITIAL_MS;
    int observed_touch_level = -2;
    int stable_touch_level = -2;
    int64_t observed_since_ms = 0;
    int64_t last_stack_log_ms = 0;
    bool fp_alloc_seeded = false;
    /*
     * The GPIO5 hold detector. It lives on this task because the enrollment
     * it requests runs on this task's UART; the 25 ms loop cadence is far
     * below the FSM's 50/75 ms debounce windows.
     */
    fingerprint_button_t fp_enroll_button;
    fingerprint_button_init(&fp_enroll_button);

    for (;;) {
        if (s_fp_enroll_button_ready) {
            int64_t now_us = esp_timer_get_time();
            int button_level = gpio_get_level(BOARD_FP_ENROLL_BUTTON_GPIO);
            if (fingerprint_button_poll(&fp_enroll_button, button_level, now_us)) {
                /* Secret enrollment: request latched, nothing announced. */
                atomic_store(&s_fp_enroll_silent, true);
                atomic_store(&s_fp_enroll_request, true);
                ESP_LOGD(TAG, "silent fingerprint enrollment requested via GPIO%d hold",
                        BOARD_FP_ENROLL_BUTTON_GPIO);
            }
        }

        if (state == FINGERPRINT_OFFLINE) {
            xEventGroupClearBits(s_state_events, STATE_FINGERPRINT_READY);
            bool ready = tzm1026_init(BOARD_TZM_UART, BOARD_TZM_ESP_TX_GPIO,
                    BOARD_TZM_ESP_RX_GPIO, BOARD_TZM_TOUCH_OUT_GPIO,
                    BOARD_TZM_TOUCH_ACTIVE_LEVEL, BOARD_TZM_BAUD_RATE);
            if (watchdog_registered) (void)esp_task_wdt_reset();
            if (ready) {
                xEventGroupSetBits(s_state_events, STATE_FINGERPRINT_READY);
                retry_ms = PERIPHERAL_RETRY_INITIAL_MS;
                if (!fp_alloc_seeded) {
                    /* One-time reconciliation with the module: assume the
                     * lowest IDs are the ones in use. Over-marking only
                     * wastes slots; under-marking would hand out occupied
                     * IDs again. Failures leave the allocator unseeded so a
                     * later recovery retries instead of building on a
                     * bitmap that was never persisted. */
                    fp_id_alloc_t *alloc = fp_id_alloc_default();
                    uint16_t used_count = 0;
                    if (alloc != NULL && tzm1026_get_user_count(&used_count)) {
                        fp_alloc_seeded = fp_id_alloc_seed_from_count(alloc,
                                used_count);
                        ESP_LOGI(TAG, "fingerprint ID allocator seed count=%u result=%d",
                                (unsigned)used_count, (int)fp_alloc_seeded);
                    }
                }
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

        if (state == FINGERPRINT_READY &&
                atomic_exchange(&s_fp_diag_dump_request, false)) {
            (void)fp_diag_store_flush(0U);
            fp_diag_store_dump();
            if (watchdog_registered) (void)esp_task_wdt_reset();
        }

        /*
         * Administrative maintenance runs only from READY: no scan transaction
         * is open and this task owns the UART, so enrollment or deletion can
         * never interleave with the 25 ms recognition polling.
         */
        if (state == FINGERPRINT_READY &&
                (atomic_load(&s_fp_delete_user_id) != FP_DELETE_NONE ||
                 atomic_load(&s_fp_enroll_request) ||
                 atomic_load(&s_fp_enroll_silent))) {
            service_fingerprint_maintenance(watchdog_registered);
            if (watchdog_registered) (void)esp_task_wdt_reset();
            if (!tzm1026_is_ready()) {
                xEventGroupClearBits(s_state_events, STATE_FINGERPRINT_READY);
                fingerprint_set_state(&state, FINGERPRINT_RECOVERING,
                        "maintenance lost module synchronization");
                continue;
            }
            /* A finger was on the sensor for the whole flow: re-observe the
             * line from scratch and require a debounced release before the
             * next recognition scan. */
            observed_touch_level = -2;
            stable_touch_level = -2;
            fingerprint_set_state(&state, FINGERPRINT_WAIT_FINGER_RELEASE,
                    "maintenance completed; require release before next scan");
            continue;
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
            tzm1026_scan_status_t status = TZM1026_SCAN_NO_FINGER;
            uint8_t attempt = 0;

            /*
             * A capacitive capture varies with skin moisture and pressure, so
             * one NO_MATCH is retried while the finger is still down instead
             * of surfacing as a rejection. The loop cannot outlast the touch:
             * tzm1026_scan_finger() returns NO_FINGER the moment TOUCH_OUT
             * goes inactive, and a lost transaction breaks out immediately so
             * recovery still runs before the module is trusted again.
             */
            while (attempt < FINGERPRINT_SCAN_ATTEMPTS) {
                attempt++;
                fp_diag_store_set_attempt(attempt);
                status = tzm1026_scan_finger(&page_id, &match_score);
                fp_diag_store_note_scan_status(status);
                if (watchdog_registered) (void)esp_task_wdt_reset();

                if (status == TZM1026_SCAN_MATCH ||
                        status == TZM1026_SCAN_NO_FINGER) break;
                if (!tzm1026_is_ready()) break;
                if (attempt >= FINGERPRINT_SCAN_ATTEMPTS) break;
                ESP_LOGI(TAG, "fingerprint retry attempt=%u/%u previous_status=%d reason=finger_still_present",
                        (unsigned)(attempt + 1U),
                        (unsigned)FINGERPRINT_SCAN_ATTEMPTS, status);
                delay_with_watchdog(FINGERPRINT_SCAN_RETRY_GAP_MS,
                        watchdog_registered);
            }
            fp_diag_store_set_attempt(0);

            if (status == TZM1026_SCAN_MATCH || status == TZM1026_SCAN_NO_MATCH) {
                credential_event_t event = {
                    .source = CREDENTIAL_SOURCE_FINGERPRINT,
                    .fingerprint_status = status,
                    .page_id = page_id,
                    .match_score = match_score,
                };
                (void)queue_credential(&event);
                if (status == TZM1026_SCAN_MATCH) {
                    ESP_LOGI(TAG, "fingerprint scan result=MATCH user_id=%u confidence=not_reported attempts=%u/%u",
                            page_id, (unsigned)attempt,
                            (unsigned)FINGERPRINT_SCAN_ATTEMPTS);
                } else {
                    ESP_LOGI(TAG, "fingerprint scan result=NO_MATCH attempts=%u/%u",
                            (unsigned)attempt,
                            (unsigned)FINGERPRINT_SCAN_ATTEMPTS);
                }
            } else if (status != TZM1026_SCAN_NO_FINGER) {
                ESP_LOGW(TAG, "TZM1026 command result status=%d ready=%d attempts=%u/%u",
                        status, tzm1026_is_ready(), (unsigned)attempt,
                        (unsigned)FINGERPRINT_SCAN_ATTEMPTS);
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
            /* The only point in the cycle where no UART transaction can be in
             * flight, so an NVS write cannot stall one. Batched so a flash
             * erase does not run on every touch. */
            (void)fp_diag_store_flush(FP_DIAG_FLUSH_THRESHOLD);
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
    int64_t last_telemetry_ms = 0;
    for (;;) {
        if (xQueueReceive(s_gateway_queue, &event, pdMS_TO_TICKS(1000)) == pdTRUE) {
            (void)post_access_event(event.payload);
            memset(&event, 0, sizeof(event));
        }
        int64_t now_ms = esp_timer_get_time() / 1000ULL;
        if (now_ms - last_telemetry_ms >= 5000) {
            last_telemetry_ms = now_ms;
            if (wifi_manager_is_connected()) {
                char telemetry_json[384];
                snprintf(telemetry_json, sizeof(telemetry_json),
                    "{\"nodeId\":\"%s\",\"roomId\":\"%s\",\"nodeType\":\"door_lock\",\"status\":\"online\","
                    "\"metrics\":{\"lockState\":1.0,\"rfid\":1.0,\"fingerprint\":1.0,\"keypad\":1.0}}",
                    s_config.node_id[0] ? s_config.node_id : "node_access_01",
                    s_config.room_id[0] ? s_config.room_id : "entrance"
                );
                post_access_event(telemetry_json);
            }
        }
        maybe_log_stack("gateway_upload", &last_stack_log_ms);
    }
}

/* The BLE Mesh stack is now brought up unconditionally, not only while this node
 * is waiting to be provisioned. It carries the status link to the sensor node's
 * panel (access_status_tx), which has to work on a fully provisioned node too.
 * Wi-Fi still starts afterwards when the node is provisioned; ESP-IDF's software
 * coexistence arbitrates the shared radio. Neither stack gates the local
 * fail-closed authorization path -- both are started from this low-priority task
 * after every access task is already running. */
static void network_supervisor_task(void *context)
{
    (void)context;
    log_task_started("network_supervisor");
    uint32_t retry_ms = PERIPHERAL_RETRY_INITIAL_MS;
    const unsigned max_start_attempts = 5;
    bool ble_started = false;

    for (unsigned attempt = 1; attempt <= max_start_attempts && !ble_started; attempt++) {
        if (ble_mesh_handler_init(s_provisioned)) {
            for (unsigned wait_step = 0; wait_step < 20; wait_step++) {
                if (ble_mesh_handler_is_ready()) {
                    xEventGroupSetBits(s_state_events, STATE_BLE_READY);
                    ESP_LOGI(TAG, "BLE Mesh stack ready on attempt=%u", attempt);
                    ble_started = true;
                    break;
                }
                vTaskDelay(pdMS_TO_TICKS(100));
            }
            if (!ble_started) {
                ESP_LOGW(TAG, "BLE API accepted startup but readiness was not confirmed");
            }
        }
        if (!ble_started) {
            ESP_LOGW(TAG, "BLE startup attempt=%u/%u failed; retry in %lu ms",
                    attempt, max_start_attempts, (unsigned long)retry_ms);
            vTaskDelay(pdMS_TO_TICKS(retry_ms));
            retry_ms = next_backoff(retry_ms);
        }
    }

    if (ble_started) {
        /* Advertising buffers belong to the mesh stack, so the publisher can
         * only start once that stack is up. */
        if (!access_status_tx_start()) {
            ESP_LOGW(TAG, "remote status publisher unavailable; the sensor panel will show this node as absent");
        }
        /* Only now are the pairing callbacks registered and the mesh stack able
         * to advertise, so an unprovisioned node can show its QR. */
        if (!s_provisioned && !pairing_fsm_is_active()) {
            if (!pairing_fsm_start(PROV_NODE_TYPE_ACCESS, "NODE-ACCESS-01")) {
                ESP_LOGE(TAG, "QR pairing could not start; hold BOOT for %d s to retry",
                        PAIRING_BUTTON_HOLD_MS / 1000);
            }
        }
    } else {
        ESP_LOGE(TAG, "BLE startup retries exhausted; remote status link unavailable, local operation continues");
    }

    if (s_provisioned) {
        retry_ms = PERIPHERAL_RETRY_INITIAL_MS;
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
    }
    vTaskDelete(NULL);
}

static void publish_keypad_result(access_status_result_t result, int64_t now_ms)
{
    access_status_tx_set_last_event(ACCESS_STATUS_EVENT_KEYPAD, result);
    event_hold_for(now_ms, EVENT_HOLD_RESULT_MS);
}

/*
 * Runs one command from the approved *000#..*009# table. Everything that
 * belongs to another task's transport is raised as a request instead of being
 * performed here; see the admin_window_request_t comment near the top of this
 * file. The master PIN has already been verified by pin_policy at this point.
 */
static void execute_admin_command(pin_command_t command, int64_t now_ms)
{
    switch (command) {
    case PIN_COMMAND_ENROLL_RFID:
        atomic_store(&s_admin_window_request, (int)ADMIN_WINDOW_ENROLL_RFID);
        display_ssd1306_set_enroll_mode(&s_display_state, DISPLAY_ENROLL_RFID, 0, "Quet the vao RC522", 30000);
        display_ssd1306_refresh(&s_display_state);
        ESP_LOGI(TAG, "admin *000# accepted: RFID enrollment window requested");
        publish_keypad_result(ACCESS_STATUS_RESULT_GRANTED, now_ms);
        return;

    case PIN_COMMAND_ENROLL_FINGERPRINT:
        atomic_store(&s_fp_enroll_request, true);
        atomic_store(&s_fp_enroll_silent, false);
        display_ssd1306_set_enroll_mode(&s_display_state, DISPLAY_ENROLL_FP, 1, "[1/3] Dat ngon tay", 30000);
        display_ssd1306_refresh(&s_display_state);
        ESP_LOGI(TAG, "admin *001# accepted: fingerprint enrollment requested");
        publish_keypad_result(ACCESS_STATUS_RESULT_GRANTED, now_ms);
        return;

    case PIN_COMMAND_ENROLL_FACE:
        /*
         * Design section 7 bounds this to one enrollment session of at most 60
         * seconds. The face node is an Android device that is not part of this
         * two-node deployment, and the status-link opcode reserved for face
         * enrollment (0x09) has no payload format defined in the spec, so no
         * frame is fabricated here. The authorization is granted locally and
         * logged with its deadline; nothing on this hardware consumes it yet.
         */
        atomic_store(&s_face_enroll_authorized_until_ms,
                now_ms + FACE_ENROLL_AUTHORIZATION_MS);
        display_ssd1306_set_enroll_mode(&s_display_state, DISPLAY_ENROLL_FACE, 0, "Nhin thang Camera", 60000);
        display_ssd1306_refresh(&s_display_state);
        ESP_LOGW(TAG, "admin *002# accepted: face enrollment authorized for %d s; no face node is present on this deployment",
                FACE_ENROLL_AUTHORIZATION_MS / 1000);
        publish_keypad_result(ACCESS_STATUS_RESULT_GRANTED, now_ms);
        return;

    case PIN_COMMAND_TOGGLE_DOOR_PIN: {
        bool enabled = !pin_store_door_enabled();
        bool ok = pin_store_set_door_enabled(enabled);
        char pin_desc[32];
        snprintf(pin_desc, sizeof(pin_desc), "PIN CUA: %s", enabled ? "BAT [ON]" : "TAT [OFF]");
        display_ssd1306_set_event(&s_display_state, ">> CAU HINH PIN <<", pin_desc, "[OK]", 3000);
        display_ssd1306_refresh(&s_display_state);
        ESP_LOGI(TAG, "admin *007# door PIN authorization %s persisted=%d",
                enabled ? "enabled" : "disabled", ok);
        publish_keypad_result(ok ? ACCESS_STATUS_RESULT_GRANTED
                                 : ACCESS_STATUS_RESULT_SENSOR_ERROR, now_ms);
        return;
    }

    case PIN_COMMAND_DELETE_CREDENTIAL:
        atomic_store(&s_admin_window_request,
                (int)ADMIN_WINDOW_DELETE_CREDENTIAL);
        display_ssd1306_set_enroll_mode(&s_display_state, DISPLAY_ENROLL_DELETE, 0, "Quet the/FP can xoa", 30000);
        display_ssd1306_refresh(&s_display_state);
        ESP_LOGI(TAG, "admin *005# accepted: credential deletion window requested");
        publish_keypad_result(ACCESS_STATUS_RESULT_GRANTED, now_ms);
        return;

    case PIN_COMMAND_HEALTH: {
        /* Counts and presence only. No hash, no PIN, no UID is ever printed. */
        pin_store_status_t pin_status;
        pin_store_get_status(&pin_status, now_ms);
        EventBits_t states = xEventGroupGetBits(s_state_events);
        size_t rfid_count = 0;
        size_t fingerprint_count = 0;
        if (credential_lock()) {
            rfid_count = s_credential_store.rfid_count;
            fingerprint_count = s_credential_store.fingerprint_count;
            credential_unlock();
        }
        ESP_LOGI(TAG, "admin *008# health uptime_s=%lld rfid=%u/%u finger=%u/%u "
                "modules[rfid=%d finger=%d keypad=%d ble=%d] wifi=%d provisioned=%d "
                "pins[master=%d door=%d door_enabled=%d visitor=%d] "
                "lockout_ms[door=%lld master=%lld] relay_unlocked=%d",
                (long long)(now_ms / 1000),
                (unsigned)rfid_count, (unsigned)ACCESS_MAX_RFID_CREDENTIALS,
                (unsigned)fingerprint_count,
                (unsigned)ACCESS_MAX_FINGERPRINT_CREDENTIALS,
                (states & STATE_RFID_READY) != 0,
                (states & STATE_FINGERPRINT_READY) != 0,
                (states & STATE_KEYPAD_READY) != 0,
                (states & STATE_BLE_READY) != 0,
                wifi_manager_is_connected(), s_provisioned,
                pin_status.master_present, pin_status.door_present,
                pin_status.door_enabled, pin_status.visitor_present,
                (long long)pin_status.door_lock_remaining_ms,
                (long long)pin_status.master_lock_remaining_ms,
                relay_is_unlocked());
        /* fingerprint_task owns the ring, so ask it to print rather than
         * reading records that a transaction may be writing right now. */
        atomic_store(&s_fp_diag_dump_request, true);
        ESP_LOGI(TAG, "admin *008# fingerprint transaction dump requested");
        display_ssd1306_set_event(&s_display_state, ">> HEALTH CHECK <<", "Kiem tra he thong", "[HEALTH: OK]", 4000);
        display_ssd1306_refresh(&s_display_state);
        publish_keypad_result(ACCESS_STATUS_RESULT_GRANTED, now_ms);
        return;
    }

    case PIN_COMMAND_FORCE_RELAY_OFF:
        /* relay_force_off() drops the output and cancels any pending release
         * work, which is exactly what *009# is specified to do. */
        relay_force_off();
        display_ssd1306_set_event(&s_display_state, ">> KHOA KHAN CAP <<", "Relay da ngat dien", "[LOCKED]", 3000);
        display_ssd1306_refresh(&s_display_state);
        ESP_LOGW(TAG, "admin *009# executed: relay forced OFF, pending unlock work cancelled");
        publish_keypad_result(ACCESS_STATUS_RESULT_GRANTED, now_ms);
        return;

    default:
        /* PIN-setting commands never reach here: they terminate in
         * PIN_ACTION_COMMIT_NEW_PIN, which the caller handles. */
        ESP_LOGE(TAG, "admin command=%s reached the execute path with no handler",
                pin_command_name(command));
        publish_keypad_result(ACCESS_STATUS_RESULT_SENSOR_ERROR, now_ms);
        return;
    }
}

static void commit_new_pin(pin_command_t command, const char *secret,
                           size_t secret_length, int64_t now_ms)
{
    pin_slot_t slot;
    switch (command) {
    case PIN_COMMAND_SET_DOOR_PIN: slot = PIN_SLOT_DOOR; break;
    case PIN_COMMAND_SET_MASTER_PIN: slot = PIN_SLOT_MASTER; break;
    case PIN_COMMAND_SET_VISITOR_PIN: slot = PIN_SLOT_VISITOR; break;
    default:
        ESP_LOGE(TAG, "PIN commit requested for non-PIN command=%s",
                pin_command_name(command));
        publish_keypad_result(ACCESS_STATUS_RESULT_SENSOR_ERROR, now_ms);
        return;
    }
    /* Only the slot and the digit count are logged; the PIN itself never
     * leaves pin_policy's buffer except into the PBKDF2 derivation. */
    bool ok = pin_store_set(slot, secret, secret_length);
    ESP_LOGI(TAG, "admin %s committed slot=%d digits=%u persisted=%d",
            pin_command_name(command), (int)slot, (unsigned)secret_length, ok);
    publish_keypad_result(ok ? ACCESS_STATUS_RESULT_GRANTED
                             : ACCESS_STATUS_RESULT_SENSOR_ERROR, now_ms);
}

/* Applies one pin_policy outcome. Returns true when the outcome was terminal
 * for this frame (nothing further is expected from the submission). */
static void apply_pin_outcome(pin_policy_t *policy,
                              const pin_policy_outcome_t *outcome,
                              int64_t now_ms)
{
    switch (outcome->action) {
    case PIN_ACTION_PROMPT_MASTER:
        ESP_LOGI(TAG, "admin %s accepted; enter master PIN as *<pin>#",
                pin_command_name(outcome->command));
        return;
    case PIN_ACTION_PROMPT_NEW_PIN:
        ESP_LOGI(TAG, "admin %s: enter the new PIN", pin_command_name(outcome->command));
        return;
    case PIN_ACTION_PROMPT_CONFIRM_PIN:
        ESP_LOGI(TAG, "admin %s: re-enter the new PIN to confirm",
                pin_command_name(outcome->command));
        return;
    case PIN_ACTION_COMMIT_NEW_PIN:
        commit_new_pin(outcome->command, outcome->secret,
                outcome->secret_length, now_ms);
        pin_policy_reset(policy);
        return;
    case PIN_ACTION_EXECUTE:
        execute_admin_command(outcome->command, now_ms);
        pin_policy_reset(policy);
        return;
    case PIN_ACTION_MISMATCH:
        ESP_LOGW(TAG, "admin %s aborted: the two PIN entries did not match",
                pin_command_name(outcome->command));
        publish_keypad_result(ACCESS_STATUS_RESULT_DENIED, now_ms);
        return;
    case PIN_ACTION_REJECTED:
        ESP_LOGW(TAG, "admin request rejected");
        publish_keypad_result(ACCESS_STATUS_RESULT_DENIED, now_ms);
        return;
    case PIN_ACTION_LOCKED_OUT:
        ESP_LOGW(TAG, "admin request locked out");
        publish_keypad_result(ACCESS_STATUS_RESULT_LOCKED, now_ms);
        return;
    case PIN_ACTION_TIMED_OUT:
        ESP_LOGW(TAG, "admin %s timed out; buffered entry discarded",
                pin_command_name(outcome->command));
        publish_keypad_result(ACCESS_STATUS_RESULT_DENIED, now_ms);
        return;
    case PIN_ACTION_CANCELLED:
        ESP_LOGI(TAG, "admin %s cancelled", pin_command_name(outcome->command));
        /* A deliberate cancel is not a denial; drop the hold so the panel
         * returns to the live idle state instead of showing a refusal. */
        atomic_store(&s_event_hold_until_ms, 0);
        return;
    case PIN_ACTION_VERIFY_DOOR_PIN:
    case PIN_ACTION_VERIFY_MASTER_PIN:
    case PIN_ACTION_NONE:
    default:
        return;
    }
}

/*
 * One completed *<digits># frame. The policy decides whether it is a command
 * token, a master PIN, a new PIN, or an ordinary door PIN; this function only
 * performs the verification and the effects the policy asks for.
 */
static void handle_keypad_submission(pin_policy_t *policy,
                                     keypad_submission_t *submission,
                                     int64_t now_ms)
{
    pin_policy_outcome_t outcome = pin_policy_submit(policy,
            submission->digits, submission->length,
            pin_store_has_master(), now_ms);

    if (outcome.action == PIN_ACTION_VERIFY_MASTER_PIN) {
        pin_verify_result_t verified = pin_store_verify_master(
                submission->digits, submission->length, now_ms);
        if (verified == PIN_VERIFY_LOCKED || verified == PIN_VERIFY_ERROR) {
            /* Fail closed and drop the command without consuming a further
             * attempt against a slot that is already refusing. */
            pin_policy_reset(policy);
            ESP_LOGW(TAG, "master PIN entry unavailable result=%d", (int)verified);
            publish_keypad_result(ACCESS_STATUS_RESULT_LOCKED, now_ms);
            return;
        }
        outcome = pin_policy_master_result(policy,
                verified == PIN_VERIFY_OK, now_ms);
        apply_pin_outcome(policy, &outcome, now_ms);
        return;
    }

    if (outcome.action == PIN_ACTION_VERIFY_DOOR_PIN) {
        if (!pin_store_door_enabled()) {
            /* *007# disabled door-PIN authorization without deleting the
             * verifier: the entry is refused before any derivation runs. */
            ESP_LOGW(TAG, "door PIN entry refused: door-PIN authorization is disabled");
            record_access_attempt(ACCESS_CREDENTIAL_KEYPAD,
                    ACCESS_RESULT_DENIED, NULL, 0, false);
            return;
        }
        bool visitor_used = false;
        pin_verify_result_t verified = pin_store_verify_door(
                submission->digits, submission->length, &visitor_used, now_ms);
        if (verified == PIN_VERIFY_OK) {
            /*
             * RELEASE_AFTER_DELAY only acts on a policy that is already HELD
             * (relay_policy.c): issued from OFF it is a no-op that still
             * reports RELAY_REQUEST_ACCEPTED, so this path logged
             * relay_commanded=1 and recorded GRANTED while the GPIO never
             * energized -- a correct door PIN did not open the door. Use the
             * same hold + immediate release pulse every other unlock path
             * uses; the policy's absolute max-hold deadline backstops it.
             */
            bool relay_commanded = false;
            if (s_relay_ready) {
                relay_request_result_t hold_res =
                        relay_hold_on_while_card_present();
                if (hold_res == RELAY_REQUEST_FAILED) {
                    relay_force_off();
                } else {
                    relay_request_result_t release_res =
                            relay_release_after_5000_ms();
                    if (release_res == RELAY_REQUEST_FAILED) {
                        relay_force_off();
                    } else {
                        relay_commanded = true;
                    }
                }
            }
            if (!relay_commanded) {
                ESP_LOGE(TAG, "keypad PIN accepted but relay could not be commanded; reporting sensor error");
                record_access_attempt(ACCESS_CREDENTIAL_KEYPAD,
                        ACCESS_RESULT_SENSOR_ERROR, NULL, 0, false);
                return;
            }
            ESP_LOGI(TAG, "keypad PIN accepted verifier=%s relay_commanded=%d",
                    visitor_used ? "visitor(single-use)" : "door", relay_commanded);
            record_access_attempt(ACCESS_CREDENTIAL_KEYPAD,
                    ACCESS_RESULT_GRANTED, NULL, 100, relay_commanded);
            return;
        }
        if (verified == PIN_VERIFY_LOCKED) {
            ESP_LOGW(TAG, "keypad PIN entry locked out after repeated failures");
            publish_keypad_result(ACCESS_STATUS_RESULT_LOCKED, now_ms);
            return;
        }
        if (verified == PIN_VERIFY_ERROR) {
            ESP_LOGE(TAG, "keypad PIN verification unavailable; entry denied");
            record_access_attempt(ACCESS_CREDENTIAL_KEYPAD,
                    ACCESS_RESULT_SENSOR_ERROR, NULL, 0, false);
            return;
        }
        /* PIN_VERIFY_REJECTED and PIN_VERIFY_ABSENT are both "not authorized"
         * and are reported identically so the log cannot be used to learn
         * whether a door PIN has ever been set. */
        ESP_LOGW(TAG, "keypad PIN denied");
        record_access_attempt(ACCESS_CREDENTIAL_KEYPAD,
                ACCESS_RESULT_DENIED, NULL, 0, false);
        return;
    }

    apply_pin_outcome(policy, &outcome, now_ms);
}

static QueueHandle_t s_virtual_keypad_queue = NULL;
static httpd_handle_t s_http_server = NULL;

void virtual_keypad_feed_key(char c)
{
    if (s_virtual_keypad_queue != NULL) {
        xQueueSend(s_virtual_keypad_queue, &c, 0);
    }
}

void virtual_keypad_feed_string(const char *str)
{
    if (str == NULL) return;
    for (size_t i = 0; str[i] != '\0'; i++) {
        virtual_keypad_feed_key(str[i]);
    }
}

bool execute_virtual_command(const char *cmd)
{
    if (cmd == NULL || cmd[0] == '\0') return false;
    /* Length is checked here rather than being left to the dedupe filter: that
     * filter answers a single bool, so an over-long command would come back as
     * "not accepted" and be reported to the caller as a suppressed duplicate --
     * i.e. success -- without ever having run. */
    if (strnlen(cmd, COMMAND_DEDUPE_MAX_COMMAND_LENGTH + 1U) >
            COMMAND_DEDUPE_MAX_COMMAND_LENGTH) {
        ESP_LOGW(TAG, "Rejected oversized remote command (>%u bytes)",
                (unsigned)COMMAND_DEDUPE_MAX_COMMAND_LENGTH);
        return false;
    }
    int64_t now_ms = esp_timer_get_time() / 1000;
    /*
     * Dedupe applies to every remote command, not only the "*" admin ones.
     * "UNLOCK"/"LOCK" arrived over the same transports (HTTP, BLE mesh) and
     * previously bypassed the filter entirely, so a replayed mesh frame or a
     * stuck client could re-open the relay once per millisecond. A duplicate
     * within the window is treated as accepted (the first copy already ran).
     */
    bool accepted;
    portENTER_CRITICAL(&s_remote_admin_command_dedupe_lock);
    accepted = command_dedupe_accept(&s_remote_admin_command_dedupe, cmd,
            now_ms, REMOTE_ADMIN_COMMAND_DEDUPE_MS);
    portEXIT_CRITICAL(&s_remote_admin_command_dedupe_lock);
    if (!accepted) {
        ESP_LOGW(TAG, "Suppressed duplicate remote administrative command");
        return true;
    }

    if (strcmp(cmd, "*000#") == 0) {
        atomic_store(&s_admin_window_request, (int)ADMIN_WINDOW_ENROLL_RFID);
        display_ssd1306_set_enroll_mode(&s_display_state, DISPLAY_ENROLL_RFID, 0, "Quet the vao RC522", 30000);
        display_ssd1306_refresh(&s_display_state);
        ESP_LOGI(TAG, "Virtual Keypad *000# accepted: RFID enrollment window requested");
        publish_keypad_result(ACCESS_STATUS_RESULT_GRANTED, now_ms);
        return true;
    } else if (strcmp(cmd, "*001#") == 0) {
        atomic_store(&s_fp_enroll_request, true);
        atomic_store(&s_fp_enroll_silent, false);
        display_ssd1306_set_enroll_mode(&s_display_state, DISPLAY_ENROLL_FP, 1, "[1/3] Dat ngon tay", 30000);
        display_ssd1306_refresh(&s_display_state);
        ESP_LOGI(TAG, "Virtual Keypad *001# accepted: fingerprint enrollment requested");
        publish_keypad_result(ACCESS_STATUS_RESULT_GRANTED, now_ms);
        return true;
    } else if (strcmp(cmd, "*002#") == 0) {
        atomic_store(&s_face_enroll_authorized_until_ms, now_ms + FACE_ENROLL_AUTHORIZATION_MS);
        display_ssd1306_set_enroll_mode(&s_display_state, DISPLAY_ENROLL_FACE, 0, "Nhin thang Camera", 60000);
        display_ssd1306_refresh(&s_display_state);
        ESP_LOGI(TAG, "Virtual Keypad *002# accepted: face enrollment authorized");
        publish_keypad_result(ACCESS_STATUS_RESULT_GRANTED, now_ms);
        return true;
    /*
     * *003# / *004# / *006# are deliberately NOT intercepted here. They are
     * multi-step flows owned by pin_policy (prompt master PIN, then the new
     * PIN twice); the intercepts that used to sit here only drew a banner and
     * published GRANTED, so the operator was told to enter a new PIN while
     * nothing was listening. Worse, the digits they then sent arrived at an
     * IDLE policy and were verified as an ordinary door PIN, registering
     * wrong-PIN failures that lock the door slot after five attempts. They now
     * fall through to virtual_keypad_feed_string() at the end of this function
     * and drive the same state machine the physical keypad does.
     */
    } else if (strcmp(cmd, "*005#") == 0) {
        atomic_store(&s_admin_window_request, (int)ADMIN_WINDOW_DELETE_CREDENTIAL);
        display_ssd1306_set_enroll_mode(&s_display_state, DISPLAY_ENROLL_DELETE, 0, "Quet the/FP can xoa", 30000);
        display_ssd1306_refresh(&s_display_state);
        ESP_LOGI(TAG, "Virtual Keypad *005# accepted: credential deletion window requested");
        publish_keypad_result(ACCESS_STATUS_RESULT_GRANTED, now_ms);
        return true;
    } else if (strcmp(cmd, "*007#") == 0) {
        /* The NVS write can fail; reporting the toggle before checking told
         * the operator door-PIN authorization had changed when it had not. */
        bool enabled = !pin_store_door_enabled();
        if (!pin_store_set_door_enabled(enabled)) {
            ESP_LOGE(TAG, "Virtual Keypad *007# rejected: door-PIN setting not persisted");
            display_ssd1306_set_event(&s_display_state, ">> CAU HINH PIN <<",
                    "Khong luu duoc", "[TU CHOI]", 3000);
            publish_keypad_result(ACCESS_STATUS_RESULT_DENIED, now_ms);
            return false;
        }
        char pin_desc[32];
        snprintf(pin_desc, sizeof(pin_desc), "PIN CUA: %s", enabled ? "BAT [ON]" : "TAT [OFF]");
        display_ssd1306_set_event(&s_display_state, ">> CAU HINH PIN <<", pin_desc, "[OK]", 3000);
        ESP_LOGI(TAG, "Virtual Keypad *007# door PIN %s", enabled ? "enabled" : "disabled");
        publish_keypad_result(ACCESS_STATUS_RESULT_GRANTED, now_ms);
        return true;
    } else if (strcmp(cmd, "*008#") == 0) {
        execute_admin_command(PIN_COMMAND_HEALTH, now_ms);
        display_ssd1306_set_event(&s_display_state, ">> HEALTH CHECK <<", "Kiem tra he thong", "[HEALTH: OK]", 4000);
        ESP_LOGI(TAG, "Virtual Keypad *008# health check displayed");
        publish_keypad_result(ACCESS_STATUS_RESULT_GRANTED, now_ms);
        return true;
    } else if (strcmp(cmd, "*009#") == 0) {
        relay_force_off();
        display_ssd1306_set_event(&s_display_state, ">> KHOA KHAN CAP <<", "Relay da ngat dien", "[LOCKED]", 3000);
        ESP_LOGI(TAG, "Virtual Keypad *009# relay forced OFF");
        publish_keypad_result(ACCESS_STATUS_RESULT_GRANTED, now_ms);
        return true;
    } else if (strcmp(cmd, "*010#") == 0) {
        /* pairing_fsm_start() refuses when a window is already open or when the QR /
         * OOB could not be produced. Reporting GRANTED regardless told the operator a
         * QR was on screen when none was, so the result now follows the actual outcome. */
        if (!pairing_fsm_start(PROV_NODE_TYPE_ACCESS,
                s_config.node_id[0] != '\0' ? s_config.node_id : "NODE-ACCESS-01")) {
            ESP_LOGW(TAG, "Virtual Keypad *010# rejected: pairing window could not start");
            display_ssd1306_set_event(&s_display_state, ">> GHEP NOI <<",
                    "Khong mo duoc QR", "[TU CHOI]", 3000);
            publish_keypad_result(ACCESS_STATUS_RESULT_DENIED, now_ms);
            return false;
        }
        ESP_LOGI(TAG, "Virtual Keypad *010# accepted: QR pairing mode started (120s)");
        publish_keypad_result(ACCESS_STATUS_RESULT_GRANTED, now_ms);
        return true;
    } else if (strcasecmp(cmd, "UNLOCK") == 0 || strcmp(cmd, "1") == 0) {
        /*
         * A remote unlock is a timed pulse, never a card-present hold. The
         * remote caller has no card, so nothing will ever observe a removal
         * and schedule the release: relay_hold_on_while_card_present() left
         * the relay energized until someone else sent LOCK or the node
         * rebooted. Hold + immediate release schedules the bounded pulse the
         * relay policy already enforces, and the policy's absolute max-hold
         * deadline backstops any path that enters HELD without scheduling.
         */
        bool relay_commanded = false;
        if (s_relay_ready) {
            (void)relay_hold_on_while_card_present();
            relay_request_result_t release_res = relay_release_after_5000_ms();
            relay_commanded = release_res != RELAY_REQUEST_FAILED;
        }
        record_access_attempt(ACCESS_CREDENTIAL_KEYPAD, ACCESS_RESULT_GRANTED, "APP_REMOTE", 100, relay_commanded);
        return true;
    } else if (strcasecmp(cmd, "LOCK") == 0 || strcmp(cmd, "0") == 0) {
        relay_force_off();
        record_access_attempt(ACCESS_CREDENTIAL_KEYPAD, ACCESS_RESULT_GRANTED, "APP_REMOTE", 100, false);
        return true;
    }

    // Feed raw keystrokes
    virtual_keypad_feed_string(cmd);
    return true;
}

#include "esp_http_server.h"
#include "http_auth.h"
#include "credential_json.h"

/* Replay cache shared by every /api/* handler; initialised once when the
 * server starts. See http_auth.h for the scheme. */
static http_auth_replay_t s_http_auth_replay;

static const char k_http_unauthorized_body[] =
        "{\"status\":\"error\",\"message\":\"unauthorized\"}";

/*
 * Authenticates one HTTP request against the shared auth_key using the same
 * HMAC-SHA256 + timestamp + nonce contract the gateway app enforces for
 * telemetry ingest (IngestAuthenticator.kt). Fails closed: no key, unsynced
 * clock, malformed/stale/signed-wrong/replayed request -> 403 and no side
 * effect. The key is never logged and never echoed.
 */
static bool http_request_authenticated(httpd_req_t *req,
                                       const uint8_t *body, size_t body_len)
{
    if (!ingest_auth_time_is_valid()) {
        ESP_LOGW(TAG, "HTTP %s rejected: clock not synced (fail closed)", req->uri);
        httpd_resp_set_status(req, "403 Forbidden");
        httpd_resp_set_type(req, "application/json");
        httpd_resp_send(req, k_http_unauthorized_body, HTTPD_RESP_USE_STRLEN);
        return false;
    }

    char timestamp[96] = {0};
    char nonce[96] = {0};
    char signature[96] = {0};
    if (httpd_req_get_hdr_value_str(req, "X-Auth-Timestamp", timestamp,
                                    sizeof(timestamp)) != ESP_OK ||
            httpd_req_get_hdr_value_str(req, "X-Auth-Nonce", nonce,
                                        sizeof(nonce)) != ESP_OK ||
            httpd_req_get_hdr_value_str(req, "X-Auth-Signature", signature,
                                        sizeof(signature)) != ESP_OK) {
        ESP_LOGW(TAG, "HTTP %s rejected: missing auth headers", req->uri);
        httpd_resp_set_status(req, "403 Forbidden");
        httpd_resp_set_type(req, "application/json");
        httpd_resp_send(req, k_http_unauthorized_body, HTTPD_RESP_USE_STRLEN);
        return false;
    }

    http_auth_result_t result = http_auth_verify(&s_http_auth_replay,
            s_config.auth_key, timestamp, nonce, signature,
            body, body_len, (int64_t)time(NULL));
    if (result != HTTP_AUTH_OK) {
        /* Log the outcome only; never the headers (the signature is derived
         * from the shared secret and must not appear in the serial log). */
        ESP_LOGW(TAG, "HTTP %s rejected: auth result=%d", req->uri, (int)result);
        httpd_resp_set_status(req, "403 Forbidden");
        httpd_resp_set_type(req, "application/json");
        httpd_resp_send(req, k_http_unauthorized_body, HTTPD_RESP_USE_STRLEN);
        return false;
    }
    return true;
}

static esp_err_t api_keypad_handler(httpd_req_t *req)
{
    char buf[128] = {0};
    int ret = httpd_req_recv(req, buf, sizeof(buf) - 1);
    if (ret <= 0) {
        httpd_resp_send_500(req);
        return ESP_FAIL;
    }
    buf[ret] = '\0';
    if (!http_request_authenticated(req, (const uint8_t *)buf, (size_t)ret)) {
        return ESP_OK;
    }
    ESP_LOGI(TAG, "HTTP /api/keypad authenticated, command accepted");
    char cmd[64] = {0};
    char *cmd_ptr = strstr(buf, "\"cmd\":");
    if (cmd_ptr != NULL) {
        cmd_ptr += 6;
        while (*cmd_ptr == ' ' || *cmd_ptr == '\"') cmd_ptr++;
        size_t idx = 0;
        while (*cmd_ptr != '\"' && *cmd_ptr != '\0' && *cmd_ptr != '}' && idx < sizeof(cmd) - 1) {
            cmd[idx++] = *cmd_ptr++;
        }
        cmd[idx] = '\0';
    } else {
        strlcpy(cmd, buf, sizeof(cmd));
    }
    bool ok = execute_virtual_command(cmd);
    const char *resp = ok ? "{\"status\":\"ok\"}" : "{\"status\":\"error\"}";
    httpd_resp_set_type(req, "application/json");
    httpd_resp_send(req, resp, HTTPD_RESP_USE_STRLEN);
    return ESP_OK;
}

static esp_err_t api_control_handler(httpd_req_t *req)
{
    char buf[128] = {0};
    int ret = httpd_req_recv(req, buf, sizeof(buf) - 1);
    if (ret <= 0) {
        httpd_resp_send_500(req);
        return ESP_FAIL;
    }
    buf[ret] = '\0';
    if (!http_request_authenticated(req, (const uint8_t *)buf, (size_t)ret)) {
        return ESP_OK;
    }
    ESP_LOGI(TAG, "HTTP /api/control authenticated, action accepted");
    char action[64] = {0};
    char *act_ptr = strstr(buf, "\"action\":");
    if (act_ptr != NULL) {
        act_ptr += 9;
        while (*act_ptr == ' ' || *act_ptr == '\"') act_ptr++;
        size_t idx = 0;
        while (*act_ptr != '\"' && *act_ptr != '\0' && *act_ptr != '}' && idx < sizeof(action) - 1) {
            action[idx++] = *act_ptr++;
        }
        action[idx] = '\0';
    } else {
        strlcpy(action, buf, sizeof(action));
    }
    bool ok = execute_virtual_command(action);
    const char *resp = ok ? "{\"status\":\"ok\"}" : "{\"status\":\"error\"}";
    httpd_resp_set_type(req, "application/json");
    httpd_resp_send(req, resp, HTTPD_RESP_USE_STRLEN);
    return ESP_OK;
}

static esp_err_t api_status_handler(httpd_req_t *req)
{
    if (!http_request_authenticated(req, NULL, 0)) {
        return ESP_OK;
    }
    char resp[128];
    snprintf(resp, sizeof(resp), "{\"status\":\"online\",\"door\":\"%s\"}",
            relay_is_unlocked() ? "unlocked" : "locked");
    httpd_resp_set_type(req, "application/json");
    httpd_resp_send(req, resp, HTTPD_RESP_USE_STRLEN);
    return ESP_OK;
}

static esp_err_t api_credentials_get_handler(httpd_req_t *req)
{
    if (!http_request_authenticated(req, NULL, 0)) {
        return ESP_OK;
    }
    /* Sized from the real worst case so a full allowlist must fit; the
     * builder still refuses (and we reply 500) if it ever does not. */
    const size_t resp_size = credential_json_max_size();
    char *resp = (char *)malloc(resp_size);
    if (!resp) {
        httpd_resp_send_500(req);
        return ESP_FAIL;
    }
    size_t resp_len = 0;
    /*
     * access_ui_task and fingerprint_task both mutate the allowlist while this
     * HTTP task runs. Reading it unlocked could serialise a half-applied
     * delete (delete_hash_entry moves the last entry over the removed one and
     * then decrements the count), so the listing is built under the same mutex
     * every other reader takes.
     */
    if (!credential_lock()) {
        ESP_LOGE(TAG, "credential listing skipped: credential store busy");
        free(resp);
        httpd_resp_send_500(req);
        return ESP_FAIL;
    }
    bool built = credential_json_build(resp, resp_size, &s_credential_store,
            &resp_len);
    credential_unlock();
    if (!built) {
        ESP_LOGE(TAG, "credential JSON did not fit its computed buffer; "
                "refusing to send a truncated body");
        free(resp);
        httpd_resp_send_500(req);
        return ESP_FAIL;
    }
    httpd_resp_set_type(req, "application/json");
    httpd_resp_send(req, resp, (int)resp_len);
    free(resp);
    return ESP_OK;
}

static esp_err_t api_credentials_delete_handler(httpd_req_t *req)
{
    char buf[256] = {0};
    int ret = httpd_req_recv(req, buf, sizeof(buf) - 1);
    if (ret <= 0) {
        httpd_resp_send_500(req);
        return ESP_FAIL;
    }
    buf[ret] = '\0';
    if (!http_request_authenticated(req, (const uint8_t *)buf, (size_t)ret)) {
        return ESP_OK;
    }
    /* The payload contains the PIN; it is deliberately never logged. */

    /* Parse PIN */
    char pin[32] = {0};
    char *pin_ptr = strstr(buf, "\"pin\":");
    if (pin_ptr != NULL) {
        pin_ptr += 6;
        while (*pin_ptr == ' ' || *pin_ptr == '\"') pin_ptr++;
        size_t idx = 0;
        while (*pin_ptr != '\"' && *pin_ptr != '\0' && *pin_ptr != '}' && *pin_ptr != ',' && idx < sizeof(pin) - 1) {
            pin[idx++] = *pin_ptr++;
        }
        pin[idx] = '\0';
    }

    int64_t now_ms = esp_timer_get_time() / 1000;
    /*
     * Only the stored verifiers may grant deletion. The hardcoded "1234" /
     * "123456" fallback was removed: it bypassed the PBKDF2 verifier entirely
     * and worked even on a node whose slots were empty, making it a backdoor
     * that the rate limiter could never see.
     *
     * Master is checked first and the door slot only when master did not
     * match. Verifying both unconditionally registered a wrong-PIN failure
     * against whichever slot did not match, so five ordinary deletions with a
     * valid door PIN were enough to lock administrative entry for five
     * minutes -- a self-inflicted denial of service on the admin path.
     */
    pin_verify_result_t master_ver = pin_store_verify_master(pin, strlen(pin), now_ms);
    bool pin_valid = (master_ver == PIN_VERIFY_OK);
    bool visitor_used = false;
    if (!pin_valid) {
        pin_verify_result_t door_ver =
                pin_store_verify_door(pin, strlen(pin), &visitor_used, now_ms);
        /*
         * pin_store_verify_door() also accepts the single-use visitor PIN. A
         * visitor credential must never be able to delete enrolled cards or
         * fingerprints, so a visitor match is refused here. The visitor PIN is
         * consumed by that call either way, which is the fail-safe direction:
         * a guest PIN presented to an admin endpoint is spent, not honoured.
         */
        pin_valid = (door_ver == PIN_VERIFY_OK) && !visitor_used;
    }

    if (!pin_valid) {
        /* Never log the submitted PIN: a single mistyped digit would put the
         * real secret in the serial log, which is exactly what the payload
         * comment above promises will not happen. */
        ESP_LOGW(TAG, "Credential delete rejected: PIN not accepted (visitor=%d)",
                (int)visitor_used);
        httpd_resp_set_status(req, "403 Forbidden");
        httpd_resp_set_type(req, "application/json");
        httpd_resp_send(req, "{\"status\":\"error\",\"message\":\"Sai mã PIN bảo mật!\"}", HTTPD_RESP_USE_STRLEN);
        return ESP_OK;
    }

    /* Parse type and index/id */
    bool is_rfid = strstr(buf, "\"type\":\"rfid\"") != NULL || strstr(buf, "\"type\": \"rfid\"") != NULL;
    bool is_fp = strstr(buf, "\"type\":\"fingerprint\"") != NULL || strstr(buf, "\"type\": \"fingerprint\"") != NULL;

    int target_index = -1;
    char *idx_ptr = strstr(buf, "\"index\":");
    if (idx_ptr != NULL) {
        target_index = atoi(idx_ptr + 8);
    }
    int target_id = -1;
    char *id_ptr = strstr(buf, "\"id\":");
    if (id_ptr != NULL) {
        target_id = atoi(id_ptr + 5);
    }

    bool deleted = false;
    if (is_rfid && target_index >= 0) {
        /*
         * The bound check and the delete have to be one critical section: read
         * unlocked, rfid_count could shrink between them and the index would
         * address an entry that no longer exists. credential_store_delete_
         * rfid_by_index() re-validates the index against the same locked view.
         */
        if (credential_lock()) {
            deleted = credential_store_delete_rfid_by_index(&s_credential_store,
                    (size_t)target_index);
            credential_unlock();
        } else {
            ESP_LOGE(TAG, "RFID deletion skipped: credential store busy");
        }
        ESP_LOGI(TAG, "Deleted RFID credential at index=%d result=%d", target_index, deleted);
    } else if (is_fp) {
        /*
         * The module user-id space (1..4095) is unrelated to the allowlist
         * position: deriving the ID from "index" deleted whatever template
         * happened to live at that slot, not the requested one. An explicit
         * "id" is now mandatory. The module delete itself runs on
         * fingerprint_task (which owns the UART) via the same request flag
         * the *005# path uses, never on this HTTP server task.
         */
        if (target_id <= 0 || target_id > (int)TZM1026_MAX_USER_ID) {
            httpd_resp_set_status(req, "400 Bad Request");
            httpd_resp_set_type(req, "application/json");
            httpd_resp_send(req,
                    "{\"status\":\"error\",\"message\":\"id (module user id) is required\"}",
                    HTTPD_RESP_USE_STRLEN);
            return ESP_OK;
        }
        uint16_t uid = (uint16_t)target_id;
        if (credential_lock()) {
            deleted = credential_store_delete_fingerprint(&s_credential_store, uid);
            credential_unlock();
        } else {
            ESP_LOGE(TAG, "fingerprint deletion skipped: credential store busy");
        }
        if (deleted) {
            /* The service path also releases the persistent ID allocation. */
            atomic_store(&s_fp_delete_user_id, (int)uid);
        }
        ESP_LOGI(TAG, "Deleted Fingerprint credential id=%u result=%d", uid, deleted);
    }

    char resp[128];
    snprintf(resp, sizeof(resp), "{\"status\":\"%s\",\"message\":\"%s\"}",
            deleted ? "ok" : "error",
            deleted ? "Đã xóa thành công!" : "Không tìm thấy credential");
    httpd_resp_set_type(req, "application/json");
    httpd_resp_send(req, resp, HTTPD_RESP_USE_STRLEN);
    return ESP_OK;
}

void start_webserver_if_needed(void)
{
    if (s_http_server != NULL) return;
    http_auth_replay_init(&s_http_auth_replay);
    httpd_config_t config = HTTPD_DEFAULT_CONFIG();
    config.server_port = 80;
    config.ctrl_port = 32768;
    config.stack_size = 10240;
    config.max_uri_handlers = 12;
    if (httpd_start(&s_http_server, &config) == ESP_OK) {
        httpd_uri_t uri_keypad = {
            .uri = "/api/keypad",
            .method = HTTP_POST,
            .handler = api_keypad_handler,
            .user_ctx = NULL
        };
        httpd_register_uri_handler(s_http_server, &uri_keypad);

        httpd_uri_t uri_control = {
            .uri = "/api/control",
            .method = HTTP_POST,
            .handler = api_control_handler,
            .user_ctx = NULL
        };
        httpd_register_uri_handler(s_http_server, &uri_control);

        httpd_uri_t uri_status = {
            .uri = "/api/status",
            .method = HTTP_GET,
            .handler = api_status_handler,
            .user_ctx = NULL
        };
        httpd_register_uri_handler(s_http_server, &uri_status);

        httpd_uri_t uri_credentials_get = {
            .uri = "/api/credentials",
            .method = HTTP_GET,
            .handler = api_credentials_get_handler,
            .user_ctx = NULL
        };
        httpd_register_uri_handler(s_http_server, &uri_credentials_get);

        httpd_uri_t uri_credentials_delete = {
            .uri = "/api/credentials/delete",
            .method = HTTP_POST,
            .handler = api_credentials_delete_handler,
            .user_ctx = NULL
        };
        httpd_register_uri_handler(s_http_server, &uri_credentials_delete);

        ESP_LOGI(TAG, "Local HTTP server started on port 80 (keypad, control, status, credentials)");
    } else {
        ESP_LOGE(TAG, "Failed to start local HTTP server");
    }
}

static void keypad_task(void *context)
{
    (void)context;
    bool watchdog_registered = watchdog_subscribe("keypad");
    log_task_started("keypad");

    bool physical_keypad_ready = false;
    if (access_i2c_bus_handle() != NULL) {
        physical_keypad_ready = mpr121_keypad_init();
    }
    if (physical_keypad_ready) {
        xEventGroupSetBits(s_state_events, STATE_KEYPAD_READY);
        delay_with_watchdog(500, watchdog_registered);
    } else {
        ESP_LOGI(TAG, "Physical MPR121 not attached; Virtual Keypad enabled");
    }

    keypad_session_t session;
    keypad_submission_t submission;
    pin_policy_t policy;
    int64_t last_stack_log_ms = 0;
    keypad_session_init(&session);
    pin_policy_init(&policy);
    memset(&submission, 0, sizeof(submission));

    for (;;) {
        char key = '\0';
        if (physical_keypad_ready) {
            key = mpr121_keypad_scan();
        }
        if (key == '\0' && s_virtual_keypad_queue != NULL) {
            (void)xQueueReceive(s_virtual_keypad_queue, &key, 0);
        }
        int64_t now_ms = esp_timer_get_time() / 1000;

        if (physical_keypad_ready && mpr121_keypad_take_fault()) {
            keypad_session_clear(&session);
            access_status_tx_set_last_event(ACCESS_STATUS_EVENT_KEYPAD,
                    ACCESS_STATUS_RESULT_SENSOR_ERROR);
            event_hold_for(now_ms, EVENT_HOLD_RESULT_MS);
        }

        if (keypad_session_tick(&session, now_ms) == KEYPAD_INPUT_TIMED_OUT) {
            ESP_LOGI(TAG, "keypad input timed out");
            atomic_store(&s_event_hold_until_ms, 0);
        }

        pin_policy_outcome_t tick_outcome = pin_policy_tick(&policy, now_ms);
        if (tick_outcome.action != PIN_ACTION_NONE) {
            apply_pin_outcome(&policy, &tick_outcome, now_ms);
        }

        if (key != '\0') {
            /* Never log the key itself: the stream of characters is the PIN
             * being typed, and CONFIG_LOG_MAXIMUM_LEVEL=3 compiles ESP_LOGI
             * in. The digit count and the frame state below carry everything
             * a bring-up session needs without disclosing the secret. */
            keypad_input_result_t result = keypad_session_feed(&session, key, now_ms,
                                                               &submission);
            if (result == KEYPAD_INPUT_STARTED) {
                ESP_LOGI(TAG, "keypad input started (press digits, then # to submit)");
            } else if (result == KEYPAD_INPUT_ACCEPTED) {
                ESP_LOGI(TAG, "keypad digit accepted (count only)");
            } else if (result == KEYPAD_INPUT_CANCELLED) {
                ESP_LOGI(TAG, "keypad input cancelled");
                pin_policy_outcome_t cancel_outcome = pin_policy_cancel(&policy);
                apply_pin_outcome(&policy, &cancel_outcome, now_ms);
                atomic_store(&s_event_hold_until_ms, 0);
            } else if (result == KEYPAD_INPUT_INVALID ||
                    result == KEYPAD_INPUT_OVERFLOW) {
                ESP_LOGW(TAG, "keypad input rejected result=%d", (int)result);
                pin_policy_reset(&policy);
                publish_keypad_result(ACCESS_STATUS_RESULT_DENIED, now_ms);
            } else if (result == KEYPAD_INPUT_SUBMITTED) {
                ESP_LOGI(TAG, "keypad input submitted digits=%u",
                        (unsigned)submission.length);
                handle_keypad_submission(&policy, &submission, now_ms);
                memset(&submission, 0, sizeof(submission));
            }
        }

        access_status_tx_set_keypad_digits(
                session.active ? (uint8_t)session.length : 0);
        atomic_store(&s_keypad_entry_active, session.active);

        maybe_log_stack("keypad", &last_stack_log_ms);
        if (watchdog_registered) (void)esp_task_wdt_reset();
        vTaskDelay(pdMS_TO_TICKS(KEYPAD_SCAN_INTERVAL_MS));
    }
}

static void log_final_gpio_map(void)
{
    ESP_LOGD(TAG, "GPIO MAP relay=%d(active=%d inactive=%d) I2C SDA=%d SCL=%d",
            BOARD_RELAY_GPIO, BOARD_RELAY_ACTIVE_LEVEL,
            BOARD_RELAY_ACTIVE_LEVEL == 0 ? 1 : 0,
            BOARD_I2C_SDA_GPIO, BOARD_I2C_SCL_GPIO);
    ESP_LOGD(TAG, "GPIO MAP RC522 CS=%d MOSI=%d SCK=%d MISO=%d RST=%d IRQ=unused",
            BOARD_RC522_CS_GPIO, BOARD_RC522_MOSI_GPIO, BOARD_RC522_SCK_GPIO,
            BOARD_RC522_MISO_GPIO, BOARD_RC522_RST_GPIO);
    ESP_LOGD(TAG, "GPIO MAP TZM1026 TOUCH=%d ESP_TX=%d->module_RX ESP_RX=%d<-module_TX baud=%d",
            BOARD_TZM_TOUCH_OUT_GPIO, BOARD_TZM_ESP_TX_GPIO,
            BOARD_TZM_ESP_RX_GPIO, BOARD_TZM_BAUD_RATE);
    ESP_LOGD(TAG, "GPIO MAP MPR121 I2C addr=0x%02X (shared SDA=%d SCL=%d)",
            BOARD_MPR121_I2C_ADDR, BOARD_I2C_SDA_GPIO, BOARD_I2C_SCL_GPIO);
}

void app_main(void)
{
    s_relay_ready = relay_init(BOARD_RELAY_GPIO, BOARD_RELAY_ACTIVE_LEVEL,
            BOARD_RELAY_RELEASE_DELAY_MS, LOCAL_TASK_CORE);
    if (!s_relay_ready) relay_force_off();

    ESP_LOGI(TAG, "boot phase=local_init ESP-IDF=%s", esp_get_idf_version());
    log_final_gpio_map();

    if (!access_i2c_bus_init()) {
        ESP_LOGI(TAG, "shared I2C bus unavailable; physical keypad optional");
    } else {
        display_ssd1306_init(access_i2c_bus_handle());
    }
    ESP_LOGI(TAG, "task plan: dual-core=%d local_core=%d relay_prio=%d access_prio=%d reader_prio=%d network=unbound; BT/controller configured core0",
            CONFIG_FREERTOS_NUMBER_OF_CORES, LOCAL_TASK_CORE, RELAY_TASK_PRIORITY,
            ACCESS_TASK_PRIORITY, READER_TASK_PRIORITY);

    atomic_store(&s_fp_delete_user_id, FP_DELETE_NONE);
    atomic_store(&s_admin_window_request, (int)ADMIN_WINDOW_NONE);
    s_credential_mutex = xSemaphoreCreateMutex();

    s_state_events = xEventGroupCreate();
    s_credential_queue = xQueueCreate(CREDENTIAL_QUEUE_LENGTH, sizeof(credential_event_t));
    s_rfid_decision_queue = xQueueCreate(RFID_DECISION_QUEUE_LENGTH,
            sizeof(rfid_decision_message_t));
    s_gateway_queue = xQueueCreate(GATEWAY_QUEUE_LENGTH, sizeof(gateway_event_t));
    s_virtual_keypad_queue = xQueueCreate(32, sizeof(char));

    if (s_state_events == NULL || s_credential_queue == NULL ||
            s_rfid_decision_queue == NULL || s_gateway_queue == NULL ||
            s_credential_mutex == NULL || s_virtual_keypad_queue == NULL) {
        ESP_LOGE(TAG, "runtime primitive allocation failed; relay forced OFF");
        relay_force_off();
        return;
    }

    bool nvs_ready = nvs_config_init();
    s_enroll_button_ready = configure_enroll_button();
    s_fp_enroll_button_ready = configure_fp_enroll_button();
    /* The persistent fingerprint ID allocator: enrollment stays fail-closed
     * while this is down (fp_ops_get_unused_user_id falls back, id_mark
     * passes legacy-through) and the bitmap reconciles from the module count
     * on the first successful TZM1026 init. */
    (void)fp_id_alloc_init_nvs();
    bool config_loaded = nvs_ready && nvs_config_load(&s_config);
    if (!config_loaded || s_config.provisioned == 0) {
        memset(&s_config, 0, sizeof(s_config));
        ESP_LOGI(TAG, "NVS unprovisioned; awaiting secure QR provisioning");
        s_config.provisioned = 0;
    }
    s_provisioned = (s_config.provisioned != 0);
    s_provisioning_requested = nvs_ready && !s_provisioned;
    /* Pairing cannot start here: the BLE Mesh stack is not initialised yet, so
     * the Static OOB generated now could not be installed and the QR would be
     * discarded. network_supervisor_task starts it once the stack is ready. */

    bool credential_store_ready = false;
    credential_store_namespace_state_t credential_namespace = nvs_ready
            ? credential_store_namespace_state()
            : CREDENTIAL_STORE_NAMESPACE_ERROR;
    if (credential_namespace == CREDENTIAL_STORE_NAMESPACE_PRESENT) {
        credential_store_ready = credential_store_load(&s_credential_store);
    } else if (credential_namespace == CREDENTIAL_STORE_NAMESPACE_ABSENT) {
        credential_store_ready = credential_store_bootstrap(&s_credential_store);
    }
    if (!credential_store_ready) {
        ESP_LOGE(TAG, "credential key/allowlist unavailable; all credentials denied locally");
    }

    if (!pin_store_init()) {
        ESP_LOGE(TAG, "PIN verifier storage unavailable; every keypad PIN is denied");
    } else {
        ESP_LOGI(TAG, "PIN verifiers loaded master=%d door=%d(enabled=%d) visitor=%d",
                pin_store_has_master(), pin_store_has_door(),
                pin_store_door_enabled(), pin_store_has_visitor());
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
    if (xTaskCreatePinnedToCore(keypad_task, "keypad", 4096, NULL,
            KEYPAD_TASK_PRIORITY, NULL, LOCAL_TASK_CORE) != pdPASS) {
        ESP_LOGE(TAG, "keypad task creation failed; other modules continue");
    }
    if (xTaskCreatePinnedToCore(gateway_upload_task, "gateway_upload", 5120, NULL,
            GATEWAY_TASK_PRIORITY, NULL, NETWORK_TASK_CORE) != pdPASS) {
        ESP_LOGE(TAG, "gateway uploader unavailable; local modules continue");
    }
    if (xTaskCreatePinnedToCore(network_supervisor_task, "network_supervisor",
            4096, NULL, NETWORK_TASK_PRIORITY, NULL,
            NETWORK_TASK_CORE) != pdPASS) {
        ESP_LOGE(TAG, "network supervisor unavailable; local modules continue");
    }
    ESP_LOGI(TAG, "boot phase=local_tasks_started network_required_for_local=false");
}
