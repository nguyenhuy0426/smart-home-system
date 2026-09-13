#include "adc_reader.h"
#include "access_status_rx.h"
#include "ble_mesh_handler.h"
#include "bme680_i2c.h"
#include "board_pins.h"
#include "display_st7789.h"
#include "environment_sensor_pipeline.h"
#include "gp2y1010au0f.h"
#include "ingest_auth.h"
#include "mq7.h"
#include "nvs_config.h"
#include "wifi_manager.h"
#include "pairing_button.h"
#include "pairing_fsm.h"
#include "prov_seal.h"


#include "driver/gpio.h"
#include "esp_http_client.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_system.h"
#include "esp_task_wdt.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include <math.h>
#include <inttypes.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#define TAG "NODE_SENSOR_MAIN"

/* All sensor/peripheral pins are centralized in board_pins.h. */
#define TELEMETRY_INTERVAL_MS 1000
#define TELEMETRY_HTTP_TIMEOUT_MS 2000
/* Physical UI review mode: alternate the implemented dark and light themes
 * every 30 seconds so both can be inspected without adding a fake button or
 * repurposing an unwired GPIO. Sensor content remains unchanged. */
#define DISPLAY_THEME_PREVIEW_INTERVAL_MS UINT64_C(30000)
#define ACCESS_STATUS_STALE_TIMEOUT_MS 5000
/* Minimum spacing between mesh replay-protection-list clears used to recover a
 * stale access status link. Long enough that the recovery is an exception, not
 * a per-render side effect on NVS and on replay protection itself. */
#define ACCESS_STATUS_RPL_RESET_INTERVAL_MS 60000

static app_config_t s_config;
static bool s_nvs_ready;
static bool s_provisioned;
static adc_manager_t s_mq7_adc_manager;
static adc_manager_t s_gp2y_adc_manager;
static gp2y_runtime_progress_t s_runtime_progress;

static const char *reset_reason_name(esp_reset_reason_t reason)
{
    switch (reason) {
    case ESP_RST_POWERON: return "power_on";
    case ESP_RST_EXT: return "external";
    case ESP_RST_SW: return "software";
    case ESP_RST_PANIC: return "panic";
    case ESP_RST_INT_WDT: return "interrupt_watchdog";
    case ESP_RST_TASK_WDT: return "task_watchdog";
    case ESP_RST_WDT: return "other_watchdog";
    case ESP_RST_DEEPSLEEP: return "deep_sleep";
    case ESP_RST_BROWNOUT: return "brownout";
    case ESP_RST_USB: return "usb";
    case ESP_RST_JTAG: return "jtag";
    case ESP_RST_EFUSE: return "efuse";
    case ESP_RST_PWR_GLITCH: return "power_glitch";
    case ESP_RST_CPU_LOCKUP: return "cpu_lockup";
    default: return "unknown";
    }
}

static void initialize_reset_counters(void)
{
    esp_reset_reason_t reason = esp_reset_reason();
    s_runtime_progress.reset_count = 1U;
    if (reason == ESP_RST_TASK_WDT || reason == ESP_RST_INT_WDT ||
            reason == ESP_RST_WDT) {
        s_runtime_progress.watchdog_reset_count = 1U;
    }
    if (reason == ESP_RST_PANIC || reason == ESP_RST_CPU_LOCKUP) {
        s_runtime_progress.panic_count = 1U;
    }
    if (reason == ESP_RST_BROWNOUT) s_runtime_progress.brownout_count = 1U;
    ESP_LOGW(TAG, "boot reset_reason=%s(%d) reset_count=%u watchdog=%u "
            "panic=%u brownout=%u", reset_reason_name(reason), reason,
            (unsigned)s_runtime_progress.reset_count,
            (unsigned)s_runtime_progress.watchdog_reset_count,
            (unsigned)s_runtime_progress.panic_count,
            (unsigned)s_runtime_progress.brownout_count);
}

static void post_telemetry(const char *url, const char *json)
{
    if (url == NULL || json == NULL) return;
    size_t json_length = strlen(json);
    ingest_auth_headers_t auth_headers;
    if (!ingest_auth_sign(s_config.auth_key, json, json_length,
            &auth_headers)) {
        ESP_LOGW(TAG, "Skipping telemetry send: request signing unavailable");
        return;
    }
    esp_http_client_config_t configuration = {
        .url = url,
        .method = HTTP_METHOD_POST,
        .timeout_ms = TELEMETRY_HTTP_TIMEOUT_MS,
    };
    esp_http_client_handle_t client = esp_http_client_init(&configuration);
    if (client == NULL) {
        ESP_LOGE(TAG, "Could not initialize telemetry HTTP client");
        return;
    }
    esp_http_client_set_post_field(client, json, json_length);
    esp_http_client_set_header(client, "Content-Type", "application/json");
    esp_http_client_set_header(client, "X-Auth-Timestamp", auth_headers.timestamp);
    esp_http_client_set_header(client, "X-Auth-Nonce", auth_headers.nonce);
    esp_http_client_set_header(client, "X-Auth-Signature", auth_headers.signature);
    esp_err_t error = esp_http_client_perform(client);
    int status_code = error == ESP_OK
            ? esp_http_client_get_status_code(client) : 0;
    if (error != ESP_OK || status_code < 200 || status_code >= 300) {
        ESP_LOGE(TAG, "Telemetry POST failed: transport=%s status=%d",
                esp_err_to_name(error), status_code);
    }
    esp_http_client_cleanup(client);
}

static TaskHandle_t s_display_task_handle;
/* Owned solely by display_task; see the RPL recovery comment there. */
static int64_t s_last_rpl_reset_ms;
static portMUX_TYPE s_sample_lock = portMUX_INITIALIZER_UNLOCKED;
static environment_raw_sensor_sample_t s_latest_sample;
static bool s_have_sample;

void display_request_immediate_render(void)
{
    if (s_display_task_handle != NULL) {
        xTaskNotifyGive(s_display_task_handle);
    }
}

static bool s_pairing_button_ready;

static bool configure_pairing_button(void)
{
    gpio_config_t pairing_button_config = {
        .pin_bit_mask = 1ULL << BOARD_PAIRING_BUTTON_GPIO,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    esp_err_t error = gpio_config(&pairing_button_config);
    if (error != ESP_OK) {
        ESP_LOGW(TAG, "BOOT button unavailable; QR pairing can only start automatically: %s",
                esp_err_to_name(error));
        return false;
    }
    return true;
}

static void display_task(void *context)
{
    (void)context;
    ESP_LOGI(TAG, "display task started (event-driven low-latency refresh)");
    pairing_button_t pairing_button;
    pairing_button_init(&pairing_button);

    for (;;) {
        (void)ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(100));

        int64_t now_ms = esp_timer_get_time() / 1000;

        /* Holding BOOT for PAIRING_BUTTON_HOLD_MS opens a fresh pairing window
         * on demand, including on an already provisioned node that has to be
         * moved to a different network. */
        if (s_pairing_button_ready &&
                pairing_button_poll(&pairing_button,
                        gpio_get_level(BOARD_PAIRING_BUTTON_GPIO) == 0, now_ms)) {
            const char *pairing_node_id = s_config.node_id[0] != '\0'
                    ? s_config.node_id : "NODE-ENV-01";
            if (pairing_fsm_start(PROV_NODE_TYPE_ENV, pairing_node_id)) {
                ESP_LOGI(TAG, "BOOT held %d s: QR pairing mode started (%d s window)",
                        PAIRING_BUTTON_HOLD_MS / 1000, PAIRING_TIMEOUT_MS / 1000);
            } else {
                ESP_LOGE(TAG, "BOOT held %d s but QR pairing could not start",
                        PAIRING_BUTTON_HOLD_MS / 1000);
            }
        }

        pairing_fsm_tick(now_ms);
        if (pairing_fsm_is_active()) {
            ++s_runtime_progress.display_cycles;
            continue;
        }

        environment_raw_sensor_sample_t sample;

        portENTER_CRITICAL(&s_sample_lock);
        sample = s_latest_sample;
        portEXIT_CRITICAL(&s_sample_lock);

        bool wifi_connected = wifi_manager_is_connected();
        bool ble_mesh_ready = ble_mesh_handler_is_ready();

        display_st7789_set_theme(DISPLAY_ST7789_THEME_LIGHT);
        access_status_snapshot_t access_status;
        int64_t access_status_age_ms = 0;
        bool access_status_have = access_status_rx_get(&access_status, &access_status_age_ms);
        bool access_status_stale = !access_status_have ||
                access_status_age_ms > ACCESS_STATUS_STALE_TIMEOUT_MS;
        /*
         * A peer reboot restarts its sequence numbers, so our replay-protection
         * list rejects every frame it sends afterwards and the link stays stale
         * forever. Clearing the RPL is the only recovery, but it also erases the
         * persisted entries, so it must not run on every 100 ms render tick:
         * that would rewrite NVS ten times a second and leave replay protection
         * permanently off. Recover at most once per interval, and only after the
         * link has been stale long enough that a transient miss is ruled out.
         */
        if (access_status_stale && ble_mesh_handler_is_provisioned()) {
            int64_t now_ms = esp_timer_get_time() / 1000;
            if (now_ms - s_last_rpl_reset_ms >= ACCESS_STATUS_RPL_RESET_INTERVAL_MS) {
                s_last_rpl_reset_ms = now_ms;
                ESP_LOGW(TAG, "access status link stale for %lld ms; clearing mesh RPL once to recover from a peer sequence reset",
                        (long long)access_status_age_ms);
                ble_mesh_handler_rpl_reset();
            }
        } else if (!access_status_stale) {
            /* The link recovered: let the next stale episode recover promptly
             * instead of waiting out the remainder of this interval. */
            s_last_rpl_reset_ms = 0;
        }

        display_st7789_render_sample_with_access(
                &sample, wifi_connected, s_provisioned, ble_mesh_ready,
                &access_status, access_status_stale, access_status_age_ms,
                access_status_rx_rssi());
        ++s_runtime_progress.display_cycles;
    }
}

static void sample_and_publish_task(void *context)
{
    (void)context;
    esp_err_t watchdog_error = esp_task_wdt_add(NULL);
    bool watchdog_subscribed = watchdog_error == ESP_OK ||
            esp_task_wdt_status(NULL) == ESP_OK;
    ESP_LOGI(TAG, "task watchdog subscription=%s result=%s timeout_config=5s",
            watchdog_subscribed ? "active" : "failed",
            esp_err_to_name(watchdog_error));
    /* Publishing prerequisites are resolved once: a gateway endpoint exists
     * only when the node holds a valid provisioning record. Local sampling
     * and the display below never depend on it. */
    char endpoint[128] = {0};
    bool publish_configured = false;
    if (s_provisioned) {
        int endpoint_length = snprintf(endpoint, sizeof(endpoint),
                "http://%s:8080/api/readings", s_config.gateway_ip);
        publish_configured = endpoint_length > 0 &&
                (size_t)endpoint_length < sizeof(endpoint);
        if (!publish_configured) {
            ESP_LOGE(TAG, "Gateway endpoint is invalid; publishing disabled, "
                    "local sampling continues");
        }
    }

    while (true) {
        int64_t cycle_started_us = esp_timer_get_time();
        /* Local core: the real sensors are sampled every cycle regardless of
         * provisioning, Wi-Fi, or gateway availability. */
        mq7_reading_t mq7_reading;
        (void)mq7_read(&mq7_reading);
        ++s_runtime_progress.mq7_cycles;

        gp2y1010au0f_reading_t gp2y_reading;
        gp2y1010au0f_get_reading(&gp2y_reading);

        bme680_data_t bme680_reading;
        (void)bme680_i2c_read(&bme680_reading);
        ++s_runtime_progress.bme680_cycles;

        /* A persistent sequence is a publishing prerequisite only; when the
         * reservation fails the local sample still reaches the display. */
        uint64_t sequence = 0;
        bool sequence_reserved = s_nvs_ready &&
                nvs_config_next_sequence(&sequence);
        if (s_nvs_ready && !sequence_reserved) {
            ESP_LOGE(TAG, "Could not reserve a persistent telemetry sequence");
        }
        bool clock_valid = ingest_auth_time_is_valid();
        environment_raw_sensor_sample_t sample = {
            .bme680_status = bme680_reading.status,
            .bme680_gas_status = bme680_reading.gas_status,
            .bme680_temperature_degc = bme680_reading.temperature_degc,
            .bme680_humidity_percent = bme680_reading.humidity_percent,
            .pressure_hpa = bme680_reading.pressure_hpa,
            .gas_resistance_ohm = bme680_reading.gas_resistance_ohm,
            .mq7_status = mq7_reading.status,
            .mq7_phase = mq7_reading.phase,
            .mq7_co_ppm = mq7_reading.co_ppm,
            .mq7_adc_millivolts = mq7_reading.adc_millivolts,
            .gp2y1010_status = gp2y_reading.status,
            .gp2y1010_sample_count = gp2y_reading.sample_count,
            .gp2y1010_raw_first = gp2y_reading.raw_first,
            .gp2y1010_raw_min = gp2y_reading.raw_min,
            .gp2y1010_raw_max = gp2y_reading.raw_max,
            .gp2y1010_raw_average = gp2y_reading.raw_filtered,
            .gp2y1010_vo_millivolts = gp2y_reading.vo_millivolts,
            .gp2y1010_voc_millivolts = gp2y_reading.voc_millivolts,
            .gp2y1010_delta_millivolts = gp2y_reading.delta_millivolts,
            .gp2y1010_direct_state = gp2y_reading.direct_state,
            .gp2y1010_calibration_state = gp2y_reading.calibration_state,
            .gp2y1010_sample_age_ms = gp2y_reading.sample_age_ms,
            .gp2y1010_direct_bench_mode = gp2y_reading.direct_bench_mode,
            .gp2y1010_saturated = gp2y_reading.saturated,
            .gp2y1010_error = gp2y_reading.error,
            .gp2y1010_last_success_us = gp2y_reading.last_success_us,
            .sequence = sequence,
            .observed_at_epoch_ms = clock_valid
                    ? (uint64_t)time(NULL) * 1000ULL : 0,
            .observed_at_uptime_ms = (uint64_t)esp_timer_get_time() / 1000,
        };

        /* Runtime evidence: one consolidated line per cycle with the real
         * status and values of every local sensor, independent of any
         * network path. NAN prints as "nan" for non-valid channels. */
        bool ble_mesh_ready = ble_mesh_handler_is_ready();
        ESP_LOGI(TAG, "sensors: BME680[%s T=%.1fC RH=%.1f%% P=%.1fhPa "
                "gas=%s R=%.0fohm] "
                "MQ7[gpio=%d ch=%d %s phase=%s samples=%u raw=%d/%d/%d "
                "avg=%d %dmV CO=%.1fppm] "
                "DUST[GP2Y1010AU0F led_gpio=%d vo_gpio=%d ch=%d "
                "electrical=DIRECT_BENCH safety_verified=0 direct=%s cal=%s "
                "status=%s samples=%u raw=%d/%d/%d filtered=%d Vo=%dmV "
                "Voc=%dmV dV=%dmV age=%ums sat=%d error=%d] "
                "BLE[ready=%s] TIME[synced=%s]",
                sensor_status_name(bme680_reading.status),
                bme680_reading.temperature_degc,
                bme680_reading.humidity_percent,
                bme680_reading.pressure_hpa,
                sensor_status_name(bme680_reading.gas_status),
                bme680_reading.gas_resistance_ohm,
                BOARD_MQ7_ADC_GPIO, BOARD_MQ7_ADC_CHANNEL,
                sensor_status_name(mq7_reading.status),
                mq7_heater_phase_name(mq7_reading.phase),
                (unsigned)mq7_reading.adc_sample_count,
                mq7_reading.adc_raw_first, mq7_reading.adc_raw_min,
                mq7_reading.adc_raw_max, mq7_reading.adc_raw_average,
                mq7_reading.adc_millivolts, mq7_reading.co_ppm,
                BOARD_GP2Y1010_LED_GPIO, BOARD_GP2Y1010_ADC_GPIO,
                BOARD_GP2Y1010_ADC_CHANNEL,
                gp2y_direct_state_name(gp2y_reading.direct_state),
                gp2y_calibration_state_name(gp2y_reading.calibration_state),
                sensor_status_name(gp2y_reading.status),
                (unsigned)gp2y_reading.sample_count,
                gp2y_reading.raw_first, gp2y_reading.raw_min,
                gp2y_reading.raw_max, gp2y_reading.raw_filtered,
                gp2y_reading.vo_millivolts, gp2y_reading.voc_millivolts,
                gp2y_reading.delta_millivolts,
                (unsigned)gp2y_reading.sample_age_ms,
                gp2y_reading.saturated, gp2y_reading.error,
                ble_mesh_ready ? "yes" : "no",
                clock_valid ? "yes" : "no");

        /* Network path: publish only when the node is provisioned, the
         * endpoint is valid, Wi-Fi is really associated, and a persistent
         * sequence was reserved. Any failure here never blocks the local
         * display update below. */
        bool wifi_connected = wifi_manager_is_connected();
        if (publish_configured && wifi_connected && sequence_reserved) {
            char json[3072];
            if (!environment_sensor_pipeline_build_reading(
                    s_config.node_id, s_config.room_id, &sample,
                    json, sizeof(json))) {
                ESP_LOGE(TAG, "Telemetry envelope construction failed");
            } else {
                post_telemetry(endpoint, json);
            }
        } else if (publish_configured && !wifi_connected) {
            ESP_LOGW(TAG, "Wi-Fi offline; sample publication skipped");
        }
        portENTER_CRITICAL(&s_sample_lock);
        s_latest_sample = sample;
        s_have_sample = true;
        portEXIT_CRITICAL(&s_sample_lock);
        display_request_immediate_render();
        ++s_runtime_progress.telemetry_cycles;
        uint32_t display_latency_ms = 0;
        adc_manager_stats_t mq7_adc_stats;
        adc_manager_stats_t gp2y_adc_stats;
        adc_manager_get_stats(&s_mq7_adc_manager, &mq7_adc_stats);
        adc_manager_get_stats(&s_gp2y_adc_manager, &gp2y_adc_stats);
        gp2y1010au0f_stats_t gp2y_stats;
        gp2y1010au0f_get_stats(&gp2y_stats);
        ESP_LOGI(TAG, "resources: task=environment_telemetry core=%d priority=%u "
                "stack_hwm_bytes=%u watchdog=%s feeds=%u cycle_ms=%u "
                "display_ms=%u heap_internal_free=%u heap_internal_min=%u "
                "heap_largest=%u mq7_adc2_lock=requests:%u acquired:%u "
                "timeouts:%u max_wait_us:%u total_wait_us:%" PRIu64 " "
                "max_hold_us:%u gp2y_adc1_lock=requests:%u acquired:%u "
                "timeouts:%u max_wait_us:%u total_wait_us:%" PRIu64 " "
                "max_hold_us:%u "
                "dust_attempts=%u cycles=%u success=%u error=%u saturated=%u "
                "hard_stop=%u timing_error=%u arms=%u/%u disarms=%u parser=%u "
                "gp2y_task=core:%d/prio:%u/stack:%u cycle_max_us:%u "
                "timing_sample_us=%u..%u timing_pulse_us=%u..%u "
                "instrument_verified=0",
                xPortGetCoreID(), (unsigned)uxTaskPriorityGet(NULL),
                (unsigned)uxTaskGetStackHighWaterMark(NULL),
                watchdog_subscribed ? "subscribed" : "unsubscribed",
                (unsigned)s_runtime_progress.watchdog_feeds,
                (unsigned)((esp_timer_get_time() - cycle_started_us) / 1000),
                (unsigned)display_latency_ms,
                (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL),
                (unsigned)heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL),
                (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL),
                (unsigned)mq7_adc_stats.lock_requests,
                (unsigned)mq7_adc_stats.lock_acquisitions,
                (unsigned)mq7_adc_stats.lock_timeouts,
                (unsigned)mq7_adc_stats.max_wait_us,
                mq7_adc_stats.total_wait_us,
                (unsigned)mq7_adc_stats.max_hold_us,
                (unsigned)gp2y_adc_stats.lock_requests,
                (unsigned)gp2y_adc_stats.lock_acquisitions,
                (unsigned)gp2y_adc_stats.lock_timeouts,
                (unsigned)gp2y_adc_stats.max_wait_us,
                gp2y_adc_stats.total_wait_us,
                (unsigned)gp2y_adc_stats.max_hold_us,
                (unsigned)gp2y_stats.read_attempts,
                (unsigned)gp2y_stats.sample_cycles,
                (unsigned)gp2y_stats.successful_readings,
                (unsigned)gp2y_stats.error_readings,
                (unsigned)gp2y_stats.saturation_readings,
                (unsigned)gp2y_stats.hard_stop_readings,
                (unsigned)gp2y_stats.timing_errors,
                (unsigned)gp2y_stats.arm_successes,
                (unsigned)gp2y_stats.arm_requests,
                (unsigned)gp2y_stats.disarm_requests,
                (unsigned)gp2y_stats.parser_errors,
                gp2y_stats.task_core,
                gp2y_stats.task_priority,
                (unsigned)gp2y_stats.task_stack_hwm_bytes,
                (unsigned)gp2y_stats.sample_cycle_max_us,
                (unsigned)gp2y_stats.sample_delay_min_us,
                (unsigned)gp2y_stats.sample_delay_max_us,
                (unsigned)gp2y_stats.pulse_width_min_us,
                (unsigned)gp2y_stats.pulse_width_max_us);

        /* Feed only after every bounded subsystem returned, the display and
         * telemetry state progressed, GPIO4 is inactive, and the shared ADC1
         * mutex has been acquired/released by this task. */
        gp2y1010au0f_watchdog_pause(true);
        bool adc_quiescent = adc_manager_lock(&s_gp2y_adc_manager,
                pdMS_TO_TICKS(100));
        bool led_inactive = gp2y1010au0f_led_is_inactive();
        if (adc_quiescent) adc_manager_unlock(&s_gp2y_adc_manager);
        if (watchdog_subscribed && adc_quiescent && led_inactive &&
                !adc_manager_is_owned_by_current_task(&s_gp2y_adc_manager)) {
            esp_err_t feed_error = esp_task_wdt_reset();
            if (feed_error == ESP_OK) ++s_runtime_progress.watchdog_feeds;
            else ESP_LOGE(TAG, "task watchdog feed failed: %s",
                    esp_err_to_name(feed_error));
        } else if (watchdog_subscribed) {
            ESP_LOGE(TAG, "task watchdog feed withheld: adc_released=%d "
                    "led_inactive=%d", adc_quiescent, led_inactive);
        }
        gp2y1010au0f_watchdog_pause(false);
        gp2y1010au0f_set_runtime_progress(&s_runtime_progress);
        vTaskDelay(pdMS_TO_TICKS(TELEMETRY_INTERVAL_MS));
    }
}

void app_main(void)
{
    /* Safety-critical first application action: no log, NVS, ADC or sensor
     * initialization precedes forcing the active-low GP2Y LED inactive. */
    bool gp2y_boot_safe = gp2y1010au0f_boot_disarm(
            BOARD_GP2Y1010_LED_GPIO);
    ESP_LOGI(TAG, "Initializing local-first environmental sensor node");
    initialize_reset_counters();
    s_nvs_ready = nvs_config_init();
    if (!s_nvs_ready) {
        ESP_LOGE(TAG, "NVS initialization failed; provisioning, publishing and "
                "stored calibration unavailable, local sensing continues");
    }
    s_provisioned = s_nvs_ready && nvs_config_load(&s_config);
    s_pairing_button_ready = configure_pairing_button();
    if (!s_provisioned) {
        /* Pairing cannot start here: ble_mesh_handler_init() has not run, so
         * the callbacks that render the QR and install the Static OOB are not
         * registered yet. It is started right after the stack comes up. */
        ESP_LOGI(TAG, "NVS unprovisioned; secure QR pairing starts once BLE Mesh is up");
    }


    sensor_calibration_config_t stored_calibration;
    (void)nvs_config_load_sensor_calibration(&stored_calibration);
    int stored_gp2y_voc_mv = 0;
    bool stored_gp2y_voc_valid = s_nvs_ready &&
            nvs_config_load_gp2y_voc(&stored_gp2y_voc_mv);
    mq7_calibration_t mq7_calibration = {
        .valid = stored_calibration.mq7_valid,
        .sensor_supply_mv = stored_calibration.mq7_sensor_supply_mv,
        .adc_divider_ratio = stored_calibration.mq7_adc_divider_ratio,
        .load_resistor_ohm = stored_calibration.mq7_load_resistor_ohm,
        .clean_air_resistance_ohm = stored_calibration.mq7_clean_air_resistance_ohm,
        .curve_a = stored_calibration.mq7_curve_a,
        .curve_b = stored_calibration.mq7_curve_b,
    };
    board_pins_report_conflicts();

    if (!gp2y_boot_safe) {
        ESP_LOGE(TAG, "GP2Y1010AU0F LED could not be forced inactive");
    }
    if (adc_manager_create(&s_mq7_adc_manager, BOARD_MQ7_ADC_UNIT)) {
        if (board_pins_is_valid_adc_channel(BOARD_MQ7_ADC_CHANNEL) &&
                board_pins_adc_channel_for_gpio(BOARD_MQ7_ADC_UNIT,
                        BOARD_MQ7_ADC_GPIO) == BOARD_MQ7_ADC_CHANNEL) {
            (void)mq7_init(&s_mq7_adc_manager, BOARD_MQ7_ADC_CHANNEL,
                    &mq7_calibration);
        } else {
            ESP_LOGE(TAG, "MQ7 GPIO%d/ADC2_CH%d mapping is invalid; sensor disabled",
                    BOARD_MQ7_ADC_GPIO, BOARD_MQ7_ADC_CHANNEL);
        }
    } else {
        ESP_LOGE(TAG, "ADC2 manager creation failed; MQ7 disabled");
    }
    if (adc_manager_create(&s_gp2y_adc_manager, BOARD_GP2Y1010_ADC_UNIT)) {
        if (board_pins_is_valid_adc_channel(BOARD_GP2Y1010_ADC_CHANNEL) &&
                board_pins_adc_channel_for_gpio(BOARD_GP2Y1010_ADC_UNIT,
                        BOARD_GP2Y1010_ADC_GPIO) == BOARD_GP2Y1010_ADC_CHANNEL) {
            if (!gp2y1010au0f_configure_direct_bench(
                    BOARD_GP2Y1010_ADC_GPIO, &s_gp2y_adc_manager,
                    BOARD_GP2Y1010_ADC_CHANNEL,
                    BOARD_GP2Y1010_DIRECT_BENCH_MODE, s_nvs_ready,
                    stored_gp2y_voc_valid, stored_gp2y_voc_mv)) {
                ESP_LOGE(TAG, "GP2Y1010AU0F direct bench configuration failed; "
                        "LED remains inactive");
            }
        } else {
            ESP_LOGE(TAG, "GP2Y1010AU0F GPIO%d/ADC1_CH%d mapping is invalid; "
                    "sampling disabled", BOARD_GP2Y1010_ADC_GPIO,
                    BOARD_GP2Y1010_ADC_CHANNEL);
        }
    } else {
        ESP_LOGE(TAG, "ADC1 manager creation failed; GP2Y1010AU0F remains "
                "LED-inactive and unsampled");
    }
    bool bme680_ready = false;
    for (unsigned attempt = 1; attempt <= 3 && !bme680_ready; ++attempt) {
        bme680_ready = bme680_i2c_init(
                BOARD_BME680_SDA_GPIO, BOARD_BME680_SCL_GPIO);
        if (!bme680_ready && attempt < 3) {
            ESP_LOGW(TAG, "BME680 initialization attempt=%u/3 failed; retrying",
                    attempt);
            vTaskDelay(pdMS_TO_TICKS(250));
        }
    }

    if (!display_st7789_init()) {
        ESP_LOGW(TAG, "ST7789 display unavailable; continuing without local display");
    }

    gp2y1010au0f_set_runtime_progress(&s_runtime_progress);
    if (!gp2y1010au0f_start_tasks(1)) {
        ESP_LOGE(TAG, "GP2Y acquisition/command tasks unavailable; LED remains "
                "inactive and the other sensors continue");
    }

    /* Local core functionality starts unconditionally: sampling and the
     * display never wait for provisioning, Wi-Fi, or the gateway.
     * Pinned to core 1 while the BT controller and the Wi-Fi stack remain on
     * the radio side/core 0. */
    if (xTaskCreatePinnedToCore(display_task,
            "display", 4096, NULL, 5, &s_display_task_handle, 1) != pdPASS) {
        ESP_LOGE(TAG, "Display task creation failed");
    }
    if (xTaskCreatePinnedToCore(sample_and_publish_task,
            "environment_telemetry", 8192, NULL, 5, NULL, 1) != pdPASS) {
        ESP_LOGE(TAG, "Telemetry task creation failed");
    }

    /* Network services start separately, each only when its real
     * prerequisites hold. Wi-Fi runs only once provisioned; BLE Mesh runs
     * regardless, because it carries the access status link from the RFID node
     * to this panel. Gating the mesh on !provisioned left a provisioned node
     * permanently blind to that link. Wi-Fi/BLE coexistence is enabled in
     * sdkconfig (CONFIG_ESP_COEX_SW_COEXIST_ENABLE), so the two share the
     * radio instead of excluding each other. */
    if (s_provisioned) {
        wifi_manager_init();
        wifi_manager_connect(s_config.wifi_ssid, s_config.wifi_pass);
        ingest_auth_time_sync_start();
    }
    if (s_nvs_ready) {
        ESP_LOGI(TAG, "Enabling BLE Mesh alongside local sensing (provisioned=%d)",
                s_provisioned);
        ble_mesh_handler_init(s_provisioned);
        bool mesh_ready = false;
        for (unsigned attempt = 0; attempt < 5 && !mesh_ready; ++attempt) {
            for (unsigned wait_step = 0; wait_step < 20; ++wait_step) {
                if (ble_mesh_handler_is_ready()) {
                    mesh_ready = true;
                    break;
                }
                vTaskDelay(pdMS_TO_TICKS(100));
            }
            if (!mesh_ready && attempt + 1 < 5) {
                ESP_LOGW(TAG, "BLE Mesh readiness attempt=%u/5 failed; retrying",
                        attempt + 1);
                ble_mesh_handler_init(s_provisioned);
            }
        }
        if (mesh_ready) {
            /* The Mesh completion callback has fired, so the controller is no
             * longer mutating provisioning/model state when the scan API is
             * registered. */
            if (!access_status_rx_start()) {
                ESP_LOGW(TAG, "BLE status receiver unavailable; local sensing continues");
            }
            /* Callbacks are registered and the stack can advertise, so an
             * unprovisioned node can now show its QR. */
            if (!s_provisioned && !pairing_fsm_is_active() &&
                    !pairing_fsm_start(PROV_NODE_TYPE_ENV, "NODE-ENV-01")) {
                ESP_LOGE(TAG, "QR pairing could not start; hold BOOT for %d s to retry",
                        PAIRING_BUTTON_HOLD_MS / 1000);
            }
        } else {
            ESP_LOGW(TAG, "BLE Mesh readiness timeout; status receiver remains stopped");
        }
    }
}
