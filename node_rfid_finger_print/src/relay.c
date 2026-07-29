#include "relay.h"
#include "relay_policy.h"

#include "driver/gpio.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "freertos/queue.h"
#include "freertos/task.h"

#define TAG "RELAY"
#define RELAY_COMMAND_QUEUE_LENGTH 4
#define RELAY_OWNER_POLL_MS 500U
#define RELAY_NOTIFY_EMERGENCY_OFF BIT0
#define RELAY_REQUIRED_RELEASE_DELAY_MS 5000U
#define RELAY_REQUIRED_RELEASE_DELAY_US 5000000LL

typedef enum {
    RELAY_COMMAND_FORCE_OFF = 0,
    RELAY_COMMAND_HOLD_ON_WHILE_CARD_PRESENT,
    RELAY_COMMAND_RELEASE_AFTER_5000_MS,
} relay_command_kind_t;

typedef struct {
    relay_command_kind_t kind;
    int64_t requested_at_us;
} relay_command_t;

static int s_relay_pin = -1;
static int s_active_level = 1;
static bool s_initialized;
static relay_policy_t s_policy;
static relay_policy_mode_t s_public_mode;
static QueueHandle_t s_command_queue;
static TaskHandle_t s_relay_task_handle;
static portMUX_TYPE s_state_lock = portMUX_INITIALIZER_UNLOCKED;

static int off_level(void)
{
    return s_active_level == 0 ? 1 : 0;
}

static void set_public_mode(relay_policy_mode_t mode)
{
    taskENTER_CRITICAL(&s_state_lock);
    s_public_mode = mode;
    taskEXIT_CRITICAL(&s_state_lock);
}

static relay_policy_mode_t public_mode(void)
{
    relay_policy_mode_t mode;
    taskENTER_CRITICAL(&s_state_lock);
    mode = s_public_mode;
    taskEXIT_CRITICAL(&s_state_lock);
    return mode;
}

static bool apply_output_transition(relay_policy_transition_t transition,
                                    const char *request)
{
    if (transition == RELAY_POLICY_TRANSITION_NONE) return true;
    const bool unlocked = transition == RELAY_POLICY_TRANSITION_ON;
    const int level = unlocked ? s_active_level : off_level();
    esp_err_t error = gpio_set_level((gpio_num_t)s_relay_pin, level);
    if (error != ESP_OK) {
        ESP_LOGE(TAG, "request=%s gpio=%d output_level=%d active_level=%d failed: %s",
                request, s_relay_pin, level, s_active_level,
                esp_err_to_name(error));
        relay_policy_init(&s_policy, RELAY_REQUIRED_RELEASE_DELAY_US);
        set_public_mode(RELAY_POLICY_OFF);
        return false;
    }
    set_public_mode(s_policy.mode);
    ESP_LOGI(TAG, "request=%s gpio=%d output_level=%d active_level=%d state=%s",
            request, s_relay_pin, level, s_active_level,
            unlocked ? "ON" : "OFF");
    return true;
}

/* esp_restart() invokes shutdown handlers. This driver-owned direct write is
 * intentionally independent of scheduler/queue health and covers controlled
 * restarts. Hardware biasing is still required during ROM/reset high-Z time. */
static void relay_shutdown_handler(void)
{
    if (s_relay_pin >= 0) {
        (void)gpio_set_level((gpio_num_t)s_relay_pin, off_level());
    }
}

static void apply_policy_command(relay_policy_command_t command,
                                 int64_t requested_at_us,
                                 const char *request)
{
    relay_policy_transition_t transition = relay_policy_apply(
            &s_policy, command, requested_at_us);
    set_public_mode(s_policy.mode);
    if (!apply_output_transition(transition, request) &&
            transition == RELAY_POLICY_TRANSITION_ON) {
        relay_shutdown_handler();
    }
}

static void apply_release_tick(void)
{
    relay_policy_transition_t transition = relay_policy_tick(
            &s_policy, esp_timer_get_time());
    set_public_mode(s_policy.mode);
    (void)apply_output_transition(transition, "RELEASE_AFTER_5000_MS");
}

static void relay_control_task(void *context)
{
    (void)context;
    bool watchdog_registered = esp_task_wdt_add(NULL) == ESP_OK;
    ESP_LOGI(TAG, "owner task started priority=%u core=%d stack=%u",
            (unsigned)uxTaskPriorityGet(NULL), xPortGetCoreID(),
            (unsigned)uxTaskGetStackHighWaterMark(NULL));

    relay_command_t command;
    int64_t last_stack_log_ms = 0;
    for (;;) {
        uint32_t notifications = 0;
        if (xTaskNotifyWait(0, UINT32_MAX, &notifications, 0) == pdTRUE &&
                (notifications & RELAY_NOTIFY_EMERGENCY_OFF) != 0) {
            apply_policy_command(RELAY_POLICY_COMMAND_FORCE_OFF,
                    esp_timer_get_time(), "EMERGENCY_OFF");
        }

        apply_release_tick();
        int64_t remaining_us = relay_policy_time_until_release_us(
                &s_policy, esp_timer_get_time());
        uint32_t wait_ms = RELAY_OWNER_POLL_MS;
        if (remaining_us >= 0) {
            uint32_t release_wait_ms =
                    (uint32_t)((remaining_us + 999LL) / 1000LL);
            if (release_wait_ms < wait_ms) wait_ms = release_wait_ms;
            if (wait_ms == 0U) wait_ms = 1U;
        }

        if (xQueueReceive(s_command_queue, &command,
                pdMS_TO_TICKS(wait_ms)) != pdTRUE) {
            apply_release_tick();
            if (watchdog_registered) (void)esp_task_wdt_reset();
            continue;
        }

        switch (command.kind) {
        case RELAY_COMMAND_FORCE_OFF:
            apply_policy_command(RELAY_POLICY_COMMAND_FORCE_OFF,
                    command.requested_at_us, "FORCE_OFF");
            break;
        case RELAY_COMMAND_HOLD_ON_WHILE_CARD_PRESENT:
            apply_policy_command(
                    RELAY_POLICY_COMMAND_HOLD_ON_WHILE_CARD_PRESENT,
                    command.requested_at_us, "HOLD_ON_WHILE_CARD_PRESENT");
            break;
        case RELAY_COMMAND_RELEASE_AFTER_5000_MS:
            apply_policy_command(RELAY_POLICY_COMMAND_RELEASE_AFTER_DELAY,
                    command.requested_at_us,
                    "RELEASE_AFTER_5000_MS_SCHEDULED");
            break;
        default:
            ESP_LOGE(TAG, "invalid relay command=%d; forcing OFF",
                    (int)command.kind);
            apply_policy_command(RELAY_POLICY_COMMAND_FORCE_OFF,
                    esp_timer_get_time(), "INVALID_COMMAND");
            break;
        }
        apply_release_tick();

        int64_t now_ms = esp_timer_get_time() / 1000;
        if (now_ms - last_stack_log_ms >= 60000) {
            ESP_LOGI(TAG, "owner stack high-water=%u words",
                    (unsigned)uxTaskGetStackHighWaterMark(NULL));
            last_stack_log_ms = now_ms;
        }
        if (watchdog_registered) (void)esp_task_wdt_reset();
    }
}

bool relay_init(int gpio_pin, int active_level, uint32_t release_delay_ms,
                BaseType_t task_core)
{
    s_initialized = false;
    s_relay_pin = gpio_pin;
    s_active_level = active_level;
    relay_policy_init(&s_policy, RELAY_REQUIRED_RELEASE_DELAY_US);
    set_public_mode(RELAY_POLICY_OFF);
    if (!GPIO_IS_VALID_OUTPUT_GPIO(gpio_pin) ||
            (active_level != 0 && active_level != 1) ||
            release_delay_ms != RELAY_REQUIRED_RELEASE_DELAY_MS) {
        ESP_LOGE(TAG, "invalid configuration gpio=%d active_level=%d release_delay_ms=%lu required_ms=%u",
                gpio_pin, active_level, (unsigned long)release_delay_ms,
                RELAY_REQUIRED_RELEASE_DELAY_MS);
        return false;
    }

    /* Program the output latch before enabling output mode to minimize a boot
     * transition. Do not call gpio_reset_pin(), which would deliberately return
     * the line to high impedance first. */
    (void)gpio_set_level((gpio_num_t)s_relay_pin, off_level());
    gpio_config_t configuration = {
        .intr_type = GPIO_INTR_DISABLE,
        .mode = GPIO_MODE_OUTPUT,
        .pin_bit_mask = 1ULL << s_relay_pin,
        .pull_down_en = off_level() == 0
                ? GPIO_PULLDOWN_ENABLE : GPIO_PULLDOWN_DISABLE,
        .pull_up_en = off_level() == 1
                ? GPIO_PULLUP_ENABLE : GPIO_PULLUP_DISABLE,
    };
    if (gpio_config(&configuration) != ESP_OK ||
            gpio_set_level((gpio_num_t)s_relay_pin, off_level()) != ESP_OK) {
        relay_shutdown_handler();
        ESP_LOGE(TAG, "GPIO initialization failed; requested safe level=%d",
                off_level());
        return false;
    }

    s_command_queue = xQueueCreate(RELAY_COMMAND_QUEUE_LENGTH,
            sizeof(relay_command_t));
    if (s_command_queue == NULL) {
        relay_shutdown_handler();
        ESP_LOGE(TAG, "command queue allocation failed; output held OFF");
        return false;
    }
    if (esp_register_shutdown_handler(relay_shutdown_handler) != ESP_OK) {
        ESP_LOGW(TAG, "controlled-restart shutdown handler registration failed");
    }

    s_initialized = true;
    if (xTaskCreatePinnedToCore(relay_control_task, "relay_owner", 3072,
            NULL, 7, &s_relay_task_handle, task_core) != pdPASS) {
        s_initialized = false;
        relay_shutdown_handler();
        ESP_LOGE(TAG, "owner task creation failed; output held OFF");
        return false;
    }
    ESP_LOGI(TAG, "safe startup gpio=%d active_level=%d inactive_level=%d release_delay_ms=%u semantics=HOLD_ON_WHILE_CARD_PRESENT/RELEASE_AFTER_5000_MS/FORCE_OFF",
            s_relay_pin, s_active_level, off_level(),
            RELAY_REQUIRED_RELEASE_DELAY_MS);
    relay_force_off();
    return true;
}

relay_request_result_t relay_hold_on_while_card_present(void)
{
    if (!s_initialized || s_command_queue == NULL) {
        ESP_LOGE(TAG, "request=HOLD_ON_WHILE_CARD_PRESENT rejected initialized=%d",
                s_initialized);
        return RELAY_REQUEST_FAILED;
    }
    if (public_mode() == RELAY_POLICY_HELD) {
        return RELAY_REQUEST_ALREADY_SATISFIED;
    }
    relay_command_t command = {
        .kind = RELAY_COMMAND_HOLD_ON_WHILE_CARD_PRESENT,
        .requested_at_us = esp_timer_get_time(),
    };
    if (xQueueSend(s_command_queue, &command, 0) != pdTRUE) {
        ESP_LOGE(TAG, "command queue overflow: request=HOLD_ON_WHILE_CARD_PRESENT rejected depth=%u",
                (unsigned)uxQueueMessagesWaiting(s_command_queue));
        relay_force_off();
        return RELAY_REQUEST_FAILED;
    }
    return RELAY_REQUEST_ACCEPTED;
}

relay_request_result_t relay_release_after_5000_ms(void)
{
    if (!s_initialized || s_command_queue == NULL) {
        relay_force_off();
        return RELAY_REQUEST_FAILED;
    }
    if (public_mode() == RELAY_POLICY_RELEASE_PENDING) {
        return RELAY_REQUEST_ALREADY_SATISFIED;
    }
    relay_command_t command = {
        .kind = RELAY_COMMAND_RELEASE_AFTER_5000_MS,
        .requested_at_us = esp_timer_get_time(),
    };
    if (xQueueSend(s_command_queue, &command, 0) != pdTRUE) {
        ESP_LOGE(TAG, "command queue overflow: request=RELEASE_AFTER_5000_MS rejected depth=%u",
                (unsigned)uxQueueMessagesWaiting(s_command_queue));
        relay_force_off();
        return RELAY_REQUEST_FAILED;
    }
    return RELAY_REQUEST_ACCEPTED;
}

void relay_force_off(void)
{
    if (!s_initialized || s_command_queue == NULL) {
        relay_shutdown_handler();
        relay_policy_init(&s_policy, RELAY_REQUIRED_RELEASE_DELAY_US);
        set_public_mode(RELAY_POLICY_OFF);
        return;
    }
    relay_command_t command = {
        .kind = RELAY_COMMAND_FORCE_OFF,
        .requested_at_us = esp_timer_get_time(),
    };
    if (xQueueSendToFront(s_command_queue, &command, 0) != pdTRUE) {
        ESP_LOGE(TAG, "command queue overflow: discarding pending commands for FORCE_OFF");
        (void)xQueueReset(s_command_queue);
        if (xQueueSendToFront(s_command_queue, &command, 0) != pdTRUE) {
            ESP_LOGE(TAG, "FORCE_OFF queue recovery failed; notifying owner emergency channel");
            if (s_relay_task_handle != NULL) {
                (void)xTaskNotify(s_relay_task_handle,
                        RELAY_NOTIFY_EMERGENCY_OFF, eSetBits);
            }
        }
    }
}

bool relay_is_unlocked(void)
{
    return public_mode() != RELAY_POLICY_OFF;
}
