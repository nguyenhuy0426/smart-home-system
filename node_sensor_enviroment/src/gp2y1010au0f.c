#include "gp2y1010au0f.h"

#include "board_pins.h"
#include "gp2y_sample_filter.h"
#include "nvs_config.h"

#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "rom/ets_sys.h"

#include <fcntl.h>
#include <inttypes.h>
#include <limits.h>
#include <string.h>
#include <unistd.h>

#define TAG "GP2Y1010AU0F"
#define GP2Y_FILTER_SAMPLE_COUNT 8U
#define GP2Y_PRECHECK_SAMPLE_COUNT 8U
#define GP2Y_SAMPLE_OFFSET_US 280U
#define GP2Y_LED_PULSE_US 320U
#define GP2Y_CYCLE_MS 10U
#define GP2Y_ADC_LOCK_TIMEOUT pdMS_TO_TICKS(100)
#define GP2Y_CONTROL_LOCK_TIMEOUT pdMS_TO_TICKS(250)
#define GP2Y_STABILIZATION_US UINT64_C(60000000)
#define GP2Y_STALE_AFTER_US UINT64_C(1000000)
#define GP2Y_SHARP_CLEAN_AIR_MAX_MV 1500
#define GP2Y_SAMPLE_TASK_STACK 8192U
#define GP2Y_COMMAND_TASK_STACK 4096U

static gpio_num_t s_led_pin = GPIO_NUM_NC;
static gpio_num_t s_adc_gpio = GPIO_NUM_NC;
static adc_reader_t s_adc_reader;
static adc_manager_t *s_adc_manager;
static adc_channel_t s_adc_channel;
static SemaphoreHandle_t s_control_mutex;
static volatile gp2y_direct_state_t s_direct_state = GP2Y_DIRECT_DISARMED;
static volatile bool s_cancel_requested = true;
static volatile bool s_watchdog_pause;
static bool s_boot_ready;
static bool s_bench_configured;
static bool s_direct_bench_mode;
static bool s_nvs_ready;
static bool s_adc_configured;
static bool s_voc_valid;
static int s_voc_millivolts;
static gp2y_calibration_state_t s_calibration_state =
        GP2Y_CAL_UNCALIBRATED;
static gp2y1010au0f_reading_t s_latest;
static gp2y1010au0f_stats_t s_stats;
static gp2y_calibration_accumulator_t s_calibration;
static gp2y_runtime_progress_t s_runtime_progress;
static gp2y_runtime_progress_t s_calibration_start_progress;
static int s_filter_raw[GP2Y_FILTER_SAMPLE_COUNT];
static int s_filter_mv[GP2Y_FILTER_SAMPLE_COUNT];
static size_t s_filter_count;
static size_t s_filter_next;
static portMUX_TYPE s_stats_lock = portMUX_INITIALIZER_UNLOCKED;
static portMUX_TYPE s_sample_timing_lock = portMUX_INITIALIZER_UNLOCKED;
static bool s_sample_timing_critical;

static bool control_take(void)
{
    return s_control_mutex != NULL &&
            xSemaphoreTake(s_control_mutex, GP2Y_CONTROL_LOCK_TIMEOUT) == pdTRUE;
}

static void control_give(void)
{
    if (s_control_mutex != NULL) (void)xSemaphoreGive(s_control_mutex);
}

static bool force_led_inactive(void)
{
    bool valid = s_led_pin >= 0;
    bool inactive = valid && gpio_set_level(s_led_pin, 1) == ESP_OK &&
            gpio_get_level(s_led_pin) == 1;
    if (!inactive) {
        portENTER_CRITICAL(&s_stats_lock);
        ++s_stats.led_errors;
        portEXIT_CRITICAL(&s_stats_lock);
    }
    return inactive;
}

static void shutdown_disarm(void)
{
    s_cancel_requested = true;
    s_direct_state = gp2y_direct_state_on_boot();
    (void)force_led_inactive();
}

bool gp2y1010au0f_led_is_inactive(void)
{
    return s_led_pin >= 0 && gpio_get_level(s_led_pin) == 1;
}

void gp2y1010au0f_watchdog_pause(bool pause)
{
    s_watchdog_pause = pause;
    if (pause) (void)force_led_inactive();
}

static sensor_status_t status_for_state(gp2y_direct_state_t state)
{
    switch (state) {
    case GP2Y_DIRECT_DISARMED: return SENSOR_STATUS_DIRECT_DISARMED;
    case GP2Y_DIRECT_ARMED:
        return s_voc_valid ? SENSOR_STATUS_VALID :
                SENSOR_STATUS_RAW_UNCALIBRATED;
    case GP2Y_ADC_LIMIT: return SENSOR_STATUS_ADC_LIMIT;
    case GP2Y_ADC_SATURATED: return SENSOR_STATUS_SATURATED;
    case GP2Y_ADC_ERROR: return SENSOR_STATUS_ADC_ERROR;
    default: return SENSOR_STATUS_ADC_ERROR;
    }
}

static void reset_filter(void)
{
    memset(s_filter_raw, 0, sizeof(s_filter_raw));
    memset(s_filter_mv, 0, sizeof(s_filter_mv));
    s_filter_count = 0U;
    s_filter_next = 0U;
}

bool gp2y1010au0f_boot_disarm(gpio_num_t led_pin)
{
    s_led_pin = led_pin;
    s_cancel_requested = true;
    s_direct_state = gp2y_direct_state_on_boot();
    if (led_pin < 0) return false;
    /* Set the output latch before changing the pad mode, then configure the
     * pad and verify HIGH. No allocation, NVS, ADC or bulk initialization is
     * allowed to precede this sequence. */
    (void)gpio_set_level(led_pin, 1);
    gpio_config_t configuration = {
        .pin_bit_mask = 1ULL << led_pin,
        /* Input remains enabled only so safety checks can read the real pad
         * level after each active-low pulse. The pin is still always driven
         * as an output; GPIO5/ADC remains unconfigured until manual arm. */
        .mode = GPIO_MODE_INPUT_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    if (gpio_config(&configuration) != ESP_OK || !force_led_inactive()) {
        ESP_LOGE(TAG, "GPIO%d could not be forced HIGH/inactive at boot",
                led_pin);
        return false;
    }

    s_boot_ready = false;
    s_bench_configured = false;
    s_adc_configured = false;
    memset(&s_adc_reader, 0, sizeof(s_adc_reader));
    memset(&s_latest, 0, sizeof(s_latest));
    memset(&s_stats, 0, sizeof(s_stats));
    gp2y_calibration_reset(&s_calibration);
    reset_filter();
    s_stats.sample_delay_min_us = UINT32_MAX;
    s_stats.pulse_width_min_us = UINT32_MAX;
    s_latest.direct_state = gp2y_direct_state_on_boot();
    s_latest.calibration_state = GP2Y_CAL_UNCALIBRATED;
    s_latest.status = SENSOR_STATUS_DIRECT_DISARMED;
    if (s_control_mutex == NULL) s_control_mutex = xSemaphoreCreateMutex();
    if (s_control_mutex == NULL) return false;
    s_boot_ready = true;
    (void)esp_register_shutdown_handler(shutdown_disarm);
    ESP_LOGW(TAG, "boot state=DIRECT_DISARMED LED_GPIO%d=HIGH ADC=unconfigured",
            led_pin);
    return true;
}

bool gp2y1010au0f_configure_direct_bench(gpio_num_t adc_gpio,
                                        adc_manager_t *adc_manager,
                                        adc_channel_t channel,
                                        bool direct_bench_mode,
                                        bool nvs_ready,
                                        bool stored_voc_valid,
                                        int stored_voc_millivolts)
{
    if (!s_boot_ready || adc_gpio < 0 || adc_manager == NULL ||
            !adc_manager->ready) return false;
    if (!control_take()) return false;
    s_adc_gpio = adc_gpio;
    s_adc_manager = adc_manager;
    s_adc_channel = channel;
    s_direct_bench_mode = direct_bench_mode;
    s_nvs_ready = nvs_ready;
    s_voc_valid = stored_voc_valid && stored_voc_millivolts >= 0 &&
            stored_voc_millivolts <= GP2Y_SHARP_CLEAN_AIR_MAX_MV;
    s_voc_millivolts = s_voc_valid ? stored_voc_millivolts : 0;
    s_calibration_state = s_voc_valid ? GP2Y_CAL_CALIBRATED :
            GP2Y_CAL_UNCALIBRATED;
    s_latest.direct_bench_mode = direct_bench_mode;
    s_latest.voc_millivolts = s_voc_millivolts;
    s_latest.calibration_state = s_calibration_state;
    s_bench_configured = true;
    control_give();
    ESP_LOGI(TAG, "configured DIRECT_BENCH=%d ADC_GPIO%d/ADC1_CH%d "
            "production_safety_verified=%d stored_voc=%s/%dmV; still disarmed",
            direct_bench_mode, adc_gpio, channel,
            BOARD_GP2Y1010_ADC_SAFETY_VERIFIED,
            s_voc_valid ? "valid" : "missing", s_voc_millivolts);
    return true;
}

static void set_fault_state(gp2y_direct_state_t state,
                            gp2y_sample_outcome_t outcome)
{
    s_cancel_requested = true;
    s_direct_state = state;
    s_latest.direct_state = state;
    s_latest.status = status_for_state(state);
    s_latest.saturated = state == GP2Y_ADC_SATURATED;
    s_latest.error = state == GP2Y_ADC_ERROR || state == GP2Y_ADC_LIMIT;
    if (s_calibration.active) {
        gp2y_calibration_invalid_reason_t reason = GP2Y_CAL_INVALID_ADC;
        if (outcome == GP2Y_SAMPLE_SATURATED)
            reason = GP2Y_CAL_INVALID_SATURATION;
        else if (outcome == GP2Y_SAMPLE_HARD_STOP)
            reason = GP2Y_CAL_INVALID_HARD_STOP;
        else if (outcome == GP2Y_SAMPLE_TIMING_ERROR)
            reason = GP2Y_CAL_INVALID_TIMING;
        else if (outcome == GP2Y_SAMPLE_LOCK_TIMEOUT)
            reason = GP2Y_CAL_INVALID_LOCK_TIMEOUT;
        bool finalized = false;
        (void)gp2y_calibration_record_invalid(&s_calibration,
                (uint64_t)esp_timer_get_time(), reason, &finalized);
        s_calibration.active = false;
        s_calibration.completed = false;
        s_calibration_state = GP2Y_CAL_STALE;
        s_latest.calibration_state = s_calibration_state;
    }
    (void)force_led_inactive();
}

bool gp2y1010au0f_direct_arm(void)
{
    portENTER_CRITICAL(&s_stats_lock);
    ++s_stats.arm_requests;
    portEXIT_CRITICAL(&s_stats_lock);
    if (!control_take()) return false;
    bool armed = false;
    s_cancel_requested = true;
    (void)force_led_inactive();
    if (!s_boot_ready || !s_bench_configured || !s_direct_bench_mode ||
            !gp2y1010au0f_led_is_inactive()) {
        ESP_LOGE(TAG, "DIRECT ARM refused: bench=%d configured=%d led_inactive=%d",
                s_direct_bench_mode, s_bench_configured,
                gp2y1010au0f_led_is_inactive());
        set_fault_state(GP2Y_ADC_ERROR, GP2Y_SAMPLE_GPIO_ERROR);
        goto done;
    }
    if (!s_adc_configured) {
        if (!adc_reader_init(&s_adc_reader, s_adc_manager, s_adc_channel)) {
            ESP_LOGE(TAG, "DIRECT ARM refused: GPIO%d ADC registration failed",
                    s_adc_gpio);
            set_fault_state(GP2Y_ADC_ERROR, GP2Y_SAMPLE_ADC_ERROR);
            goto done;
        }
        s_adc_configured = true;
    }
    if (!adc_manager_lock(s_adc_manager, GP2Y_ADC_LOCK_TIMEOUT)) {
        ESP_LOGE(TAG, "DIRECT ARM refused: ADC1 mutex timeout");
        portENTER_CRITICAL(&s_stats_lock);
        ++s_stats.adc_lock_timeouts;
        portEXIT_CRITICAL(&s_stats_lock);
        set_fault_state(GP2Y_ADC_ERROR, GP2Y_SAMPLE_LOCK_TIMEOUT);
        goto done;
    }
    adc_sample_result_t precheck;
    sensor_status_t precheck_status = adc_reader_read_locked(&s_adc_reader,
            GP2Y_PRECHECK_SAMPLE_COUNT, 100U, &precheck);
    adc_manager_unlock(s_adc_manager);
    portENTER_CRITICAL(&s_stats_lock);
    s_stats.precheck_raw_min = precheck.raw_min;
    s_stats.precheck_raw_max = precheck.raw_max;
    s_stats.precheck_raw_average = precheck.raw_average;
    s_stats.precheck_millivolts = precheck.calibrated_millivolts;
    portEXIT_CRITICAL(&s_stats_lock);
    ESP_LOGI(TAG, "DIRECT ARM precheck GPIO%d ADC1_CH%d samples=%u raw_min=%d "
            "raw_max=%d raw_avg=%d calibrated=%dmV LED=inactive",
            s_adc_gpio, s_adc_channel, (unsigned)precheck.sample_count,
            precheck.raw_min, precheck.raw_max, precheck.raw_average,
            precheck.calibrated_millivolts);
    gp2y_adc_limits_t limits = {
        .caution_mv = BOARD_GP2Y1010_ADC_CAUTION_MV,
        .hard_stop_mv = BOARD_GP2Y1010_ADC_HARD_STOP_MV,
        .saturation_raw_min = 4095 - BOARD_GP2Y1010_ADC_SATURATION_MARGIN,
    };
    gp2y_adc_evaluation_t evaluation =
            (precheck_status == SENSOR_STATUS_VALID ||
             precheck_status == SENSOR_STATUS_SATURATED)
            ? gp2y_evaluate_adc(precheck.raw_min, precheck.raw_max,
                    precheck.raw_average, precheck.calibrated_millivolts,
                    &limits)
            : GP2Y_ADC_INVALID;
    if (evaluation == GP2Y_ADC_SATURATION) {
        ESP_LOGE(TAG, "DIRECT ARM refused: ADC_SATURATED raw_max=%d threshold=%d",
                precheck.raw_max, limits.saturation_raw_min);
        portENTER_CRITICAL(&s_stats_lock);
        ++s_stats.saturation_readings;
        portEXIT_CRITICAL(&s_stats_lock);
        set_fault_state(GP2Y_ADC_SATURATED, GP2Y_SAMPLE_SATURATED);
        goto done;
    }
    if (evaluation == GP2Y_ADC_HARD_STOP) {
        ESP_LOGE(TAG, "DIRECT ARM refused: ADC_LIMIT %dmV >= %dmV software stop",
                precheck.calibrated_millivolts, limits.hard_stop_mv);
        portENTER_CRITICAL(&s_stats_lock);
        ++s_stats.hard_stop_readings;
        portEXIT_CRITICAL(&s_stats_lock);
        set_fault_state(GP2Y_ADC_LIMIT, GP2Y_SAMPLE_HARD_STOP);
        goto done;
    }
    if (evaluation == GP2Y_ADC_INVALID) {
        ESP_LOGE(TAG, "DIRECT ARM refused: ADC_ERROR precheck=%s",
                sensor_status_name(precheck_status));
        portENTER_CRITICAL(&s_stats_lock);
        ++s_stats.adc_errors;
        portEXIT_CRITICAL(&s_stats_lock);
        set_fault_state(GP2Y_ADC_ERROR, GP2Y_SAMPLE_ADC_ERROR);
        goto done;
    }
    if (evaluation == GP2Y_ADC_CAUTION) {
        ESP_LOGW(TAG, "DIRECT ARM caution: %dmV >= %dmV; hard stop remains %dmV",
                precheck.calibrated_millivolts, limits.caution_mv,
                limits.hard_stop_mv);
    }
    reset_filter();
    s_latest.sample_count = 0U;
    s_latest.direct_state = GP2Y_DIRECT_ARMED;
    s_latest.status = status_for_state(GP2Y_DIRECT_ARMED);
    s_latest.saturated = false;
    s_latest.error = false;
    s_direct_state = gp2y_direct_state_after_precheck(evaluation);
    s_cancel_requested = false;
    portENTER_CRITICAL(&s_stats_lock);
    ++s_stats.arm_successes;
    portEXIT_CRITICAL(&s_stats_lock);
    armed = true;
    ESP_LOGW(TAG, "state=DIRECT_ARMED direct wiring authorized for clean-air "
            "bench only; software thresholds are not electrical protection");

done:
    (void)force_led_inactive();
    control_give();
    return armed;
}

void gp2y1010au0f_direct_disarm(void)
{
    portENTER_CRITICAL(&s_stats_lock);
    ++s_stats.disarm_requests;
    portEXIT_CRITICAL(&s_stats_lock);
    s_cancel_requested = true;
    (void)force_led_inactive();
    if (!control_take()) return;
    if (s_calibration.active) {
        gp2y_calibration_reset(&s_calibration);
        s_calibration_state = s_voc_valid ? GP2Y_CAL_CALIBRATED :
                GP2Y_CAL_UNCALIBRATED;
    }
    s_direct_state = gp2y_direct_state_after_disarm();
    s_latest.direct_state = gp2y_direct_state_after_disarm();
    s_latest.status = SENSOR_STATUS_DIRECT_DISARMED;
    s_latest.calibration_state = s_calibration_state;
    s_latest.saturated = false;
    s_latest.error = false;
    (void)force_led_inactive();
    control_give();
    ESP_LOGW(TAG, "state=DIRECT_DISARMED LED=HIGH automatic_retry=off");
}

static bool progress_advanced(const gp2y_runtime_progress_t *start,
                              const gp2y_runtime_progress_t *current)
{
    return current->bme680_cycles > start->bme680_cycles &&
            current->mq7_cycles > start->mq7_cycles &&
            current->display_cycles > start->display_cycles &&
            current->telemetry_cycles > start->telemetry_cycles;
}

bool gp2y1010au0f_calibration_start(void)
{
    if (!control_take()) return false;
    uint64_t now_us = (uint64_t)esp_timer_get_time();
    bool ready = s_direct_state == GP2Y_DIRECT_ARMED &&
            !s_cancel_requested && now_us >= GP2Y_STABILIZATION_US &&
            s_stats.arm_successes > 0U;
    if (!ready) {
        ESP_LOGE(TAG, "CAL START refused: direct=%s uptime_s=%" PRIu64
                " required_stabilization_s=60 precheck_passed=%d",
                gp2y_direct_state_name(s_direct_state), now_us / UINT64_C(1000000),
                s_stats.arm_successes > 0U);
        control_give();
        return false;
    }
    (void)gp2y_calibration_start(&s_calibration, now_us);
    s_calibration_start_progress = s_runtime_progress;
    s_calibration_state = GP2Y_CAL_CALIBRATING;
    s_latest.calibration_state = s_calibration_state;
    control_give();
    ESP_LOGW(TAG, "state=CALIBRATING duration=600s candidate=median_of_600_"
            "one_second_medians NVS_auto_write=off");
    return true;
}

void gp2y1010au0f_calibration_abort(void)
{
    if (!control_take()) return;
    gp2y_calibration_reset(&s_calibration);
    s_calibration_state = s_voc_valid ? GP2Y_CAL_CALIBRATED :
            GP2Y_CAL_UNCALIBRATED;
    s_latest.calibration_state = s_calibration_state;
    control_give();
    ESP_LOGW(TAG, "calibration aborted; NVS unchanged state=%s",
            gp2y_calibration_state_name(s_calibration_state));
}

static void log_calibration_summary(void)
{
    const gp2y_calibration_summary_t *summary = &s_calibration.summary;
    adc_manager_stats_t adc_stats;
    adc_manager_get_stats(s_adc_manager, &adc_stats);
    ESP_LOGI(TAG, "CAL RESULT valid_samples=%u invalid_samples=%u valid_seconds=%u "
            "invalid_seconds=%u min=%dmV max=%dmV mean=%.2fmV median=%dmV "
            "p05=%d p10=%d p90=%d p95=%d stddev=%.2f MAD=%d first60=%d "
            "last60=%d drift=%d candidate_voc=%d",
            (unsigned)summary->valid_samples, (unsigned)summary->invalid_samples,
            (unsigned)summary->valid_seconds, (unsigned)summary->invalid_seconds,
            summary->minimum_mv, summary->maximum_mv, summary->mean_mv,
            summary->median_mv, summary->percentile_5_mv,
            summary->percentile_10_mv, summary->percentile_90_mv,
            summary->percentile_95_mv, summary->standard_deviation_mv,
            summary->mad_mv, summary->first_minute_median_mv,
            summary->last_minute_median_mv, summary->drift_mv,
            summary->candidate_voc_mv);
    ESP_LOGI(TAG, "CAL GUARDS adc_error=%u saturation=%u hard_stop=%u timing=%u "
            "lock_timeout=%u progress=BME:%u->%u MQ7:%u->%u DISPLAY:%u->%u "
            "TELEMETRY:%u->%u watchdog_feed:%u->%u reset=%u->%u panic=%u->%u "
            "brownout=%u->%u watchdog_reset=%u->%u adc_lock_requests=%u "
            "adc_lock_timeouts=%u adc_max_wait_us=%u adc_total_wait_us=%" PRIu64,
            (unsigned)summary->adc_errors,
            (unsigned)summary->saturation_count,
            (unsigned)summary->hard_stop_count,
            (unsigned)summary->timing_failures,
            (unsigned)summary->lock_timeouts,
            (unsigned)s_calibration_start_progress.bme680_cycles,
            (unsigned)s_runtime_progress.bme680_cycles,
            (unsigned)s_calibration_start_progress.mq7_cycles,
            (unsigned)s_runtime_progress.mq7_cycles,
            (unsigned)s_calibration_start_progress.display_cycles,
            (unsigned)s_runtime_progress.display_cycles,
            (unsigned)s_calibration_start_progress.telemetry_cycles,
            (unsigned)s_runtime_progress.telemetry_cycles,
            (unsigned)s_calibration_start_progress.watchdog_feeds,
            (unsigned)s_runtime_progress.watchdog_feeds,
            (unsigned)s_calibration_start_progress.reset_count,
            (unsigned)s_runtime_progress.reset_count,
            (unsigned)s_calibration_start_progress.panic_count,
            (unsigned)s_runtime_progress.panic_count,
            (unsigned)s_calibration_start_progress.brownout_count,
            (unsigned)s_runtime_progress.brownout_count,
            (unsigned)s_calibration_start_progress.watchdog_reset_count,
            (unsigned)s_runtime_progress.watchdog_reset_count,
            (unsigned)adc_stats.lock_requests,
            (unsigned)adc_stats.lock_timeouts,
            (unsigned)adc_stats.max_wait_us,
            adc_stats.total_wait_us);
}

bool gp2y1010au0f_calibration_commit(void)
{
    if (!control_take()) return false;
    const gp2y_calibration_summary_t *summary = &s_calibration.summary;
    bool severe_unchanged = s_runtime_progress.reset_count ==
                    s_calibration_start_progress.reset_count &&
            s_runtime_progress.watchdog_reset_count ==
                    s_calibration_start_progress.watchdog_reset_count &&
            s_runtime_progress.panic_count ==
                    s_calibration_start_progress.panic_count &&
            s_runtime_progress.brownout_count ==
                    s_calibration_start_progress.brownout_count;
    bool candidate_in_range = summary->candidate_voc_mv >= summary->minimum_mv &&
            summary->candidate_voc_mv <= summary->maximum_mv;
    bool guards_pass = s_calibration.completed &&
            gp2y_calibration_has_enough_data(&s_calibration) &&
            summary->adc_errors == 0U && summary->saturation_count == 0U &&
            summary->hard_stop_count == 0U && summary->timing_failures == 0U &&
            summary->lock_timeouts == 0U && severe_unchanged &&
            progress_advanced(&s_calibration_start_progress,
                    &s_runtime_progress) && candidate_in_range && s_nvs_ready;
    if (summary->candidate_voc_mv > GP2Y_SHARP_CLEAN_AIR_MAX_MV) {
        ESP_LOGE(TAG, "CAL COMMIT refused: candidate Voc %dmV exceeds Sharp "
                "clean-air maximum %dmV", summary->candidate_voc_mv,
                GP2Y_SHARP_CLEAN_AIR_MAX_MV);
        guards_pass = false;
    }
    if (!guards_pass) {
        ESP_LOGE(TAG, "CAL COMMIT refused: completed=%d enough=%d faults=%u/%u/"
                "%u/%u/%u progress=%d severe_unchanged=%d range=%d nvs=%d",
                s_calibration.completed,
                gp2y_calibration_has_enough_data(&s_calibration),
                (unsigned)summary->adc_errors,
                (unsigned)summary->saturation_count,
                (unsigned)summary->hard_stop_count,
                (unsigned)summary->timing_failures,
                (unsigned)summary->lock_timeouts,
                progress_advanced(&s_calibration_start_progress,
                        &s_runtime_progress), severe_unchanged,
                candidate_in_range, s_nvs_ready);
        control_give();
        return false;
    }
    int verified_voc = 0;
    bool committed = nvs_config_commit_gp2y_voc(
            summary->candidate_voc_mv, &verified_voc) &&
            verified_voc == summary->candidate_voc_mv;
    if (committed) {
        s_voc_valid = true;
        s_voc_millivolts = verified_voc;
        s_calibration_state = GP2Y_CAL_CALIBRATED;
        s_latest.voc_millivolts = verified_voc;
        s_latest.delta_millivolts = gp2y_delta_millivolts(
                s_latest.vo_millivolts, verified_voc);
        s_latest.calibration_state = s_calibration_state;
        s_latest.status = SENSOR_STATUS_VALID;
    }
    control_give();
    ESP_LOGI(TAG, "CAL COMMIT %s candidate=%dmV readback=%dmV",
            committed ? "verified" : "failed_previous_preserved",
            summary->candidate_voc_mv, verified_voc);
    return committed;
}

static void log_status(void)
{
    gp2y1010au0f_reading_t reading;
    gp2y1010au0f_stats_t stats;
    gp2y1010au0f_get_reading(&reading);
    gp2y1010au0f_get_stats(&stats);
    ESP_LOGI(TAG, "STATUS direct=%s calibration=%s electrical=DIRECT_BENCH "
            "production_safety_verified=0 LED=%s raw=%d min=%d max=%d Vo=%dmV "
            "Voc=%dmV dV=%dmV age=%ums saturation=%d error=%d arms=%u/%u "
            "disarms=%u parser_errors=%u",
            gp2y_direct_state_name(reading.direct_state),
            gp2y_calibration_state_name(reading.calibration_state),
            gp2y1010au0f_led_is_inactive() ? "HIGH/inactive" : "LOW/active",
            reading.raw_filtered, reading.raw_min, reading.raw_max,
            reading.vo_millivolts, reading.voc_millivolts,
            reading.delta_millivolts, (unsigned)reading.sample_age_ms,
            reading.saturated, reading.error, (unsigned)stats.arm_successes,
            (unsigned)stats.arm_requests, (unsigned)stats.disarm_requests,
            (unsigned)stats.parser_errors);
    if (s_calibration.completed) log_calibration_summary();
}

void gp2y1010au0f_execute_command(gp2y_command_t command)
{
    switch (command) {
    case GP2Y_COMMAND_STATUS: log_status(); break;
    case GP2Y_COMMAND_DIRECT_ARM: (void)gp2y1010au0f_direct_arm(); break;
    case GP2Y_COMMAND_DIRECT_DISARM: gp2y1010au0f_direct_disarm(); break;
    case GP2Y_COMMAND_CAL_START: (void)gp2y1010au0f_calibration_start(); break;
    case GP2Y_COMMAND_CAL_STATUS: log_status(); break;
    case GP2Y_COMMAND_CAL_COMMIT: (void)gp2y1010au0f_calibration_commit(); break;
    case GP2Y_COMMAND_CAL_ABORT: gp2y1010au0f_calibration_abort(); break;
    case GP2Y_COMMAND_UNKNOWN:
    case GP2Y_COMMAND_OVERSIZED:
        portENTER_CRITICAL(&s_stats_lock);
        ++s_stats.parser_errors;
        portEXIT_CRITICAL(&s_stats_lock);
        ESP_LOGW(TAG, "command rejected (%s); accepted: GP2Y STATUS | GP2Y "
                "DIRECT ARM | GP2Y DIRECT DISARM | GP2Y CAL START | GP2Y CAL "
                "STATUS | GP2Y CAL COMMIT | GP2Y CAL ABORT",
                command == GP2Y_COMMAND_OVERSIZED ? "oversized" : "unknown");
        break;
    case GP2Y_COMMAND_NONE: break;
    default: break;
    }
}

static bool sample_adc_lock(void *context)
{
    return adc_manager_lock(context, GP2Y_ADC_LOCK_TIMEOUT);
}

static void sample_adc_unlock(void *context)
{
    adc_manager_unlock(context);
}

static bool sample_set_led(void *context, bool active)
{
    (void)context;
    if (active && !s_sample_timing_critical) {
        /* Runtime evidence showed a task-preempted 564 us LOW pulse. Keep
         * only the active-low sample window non-preemptible; the ADC mutex is
         * already held before this point and all cleanup paths call this
         * function with active=false. */
        portENTER_CRITICAL(&s_sample_timing_lock);
        s_sample_timing_critical = true;
    }
    bool level_ok = gpio_set_level(s_led_pin, active ? 0 : 1) == ESP_OK &&
            gpio_get_level(s_led_pin) == (active ? 0 : 1);
    if ((!active || !level_ok) && s_sample_timing_critical) {
        s_sample_timing_critical = false;
        portEXIT_CRITICAL(&s_sample_timing_lock);
    }
    return level_ok;
}

static void sample_delay(void *context, uint32_t delay_us)
{
    (void)context;
    ets_delay_us(delay_us);
}

static bool sample_read_adc_raw(void *context, int *raw)
{
    (void)context;
    return adc_reader_read_raw_locked(&s_adc_reader, raw);
}

static bool sample_calibrate_adc(void *context, int raw, int *millivolts)
{
    (void)context;
    return adc_reader_calibrate_raw(&s_adc_reader, raw, millivolts);
}

static uint64_t sample_now(void *context)
{
    (void)context;
    return (uint64_t)esp_timer_get_time();
}

static bool sample_cancelled(void *context)
{
    (void)context;
    return s_cancel_requested || s_watchdog_pause ||
            s_direct_state != GP2Y_DIRECT_ARMED;
}

static void record_timing(const gp2y_sample_transaction_result_t *sample,
                          uint32_t cycle_us)
{
    portENTER_CRITICAL(&s_stats_lock);
    ++s_stats.sample_cycles;
    if (sample->sample_delay_us > 0U &&
            sample->sample_delay_us < s_stats.sample_delay_min_us)
        s_stats.sample_delay_min_us = sample->sample_delay_us;
    if (sample->sample_delay_us > s_stats.sample_delay_max_us)
        s_stats.sample_delay_max_us = sample->sample_delay_us;
    if (sample->pulse_width_us > 0U &&
            sample->pulse_width_us < s_stats.pulse_width_min_us)
        s_stats.pulse_width_min_us = sample->pulse_width_us;
    if (sample->pulse_width_us > s_stats.pulse_width_max_us)
        s_stats.pulse_width_max_us = sample->pulse_width_us;
    if (cycle_us > s_stats.sample_cycle_max_us)
        s_stats.sample_cycle_max_us = cycle_us;
    portEXIT_CRITICAL(&s_stats_lock);
}

static void log_calibration_second(void)
{
    uint16_t second = s_calibration.current_second;
    if (second == 0U || second > GP2Y_CALIBRATION_SECONDS) return;
    const gp2y_second_aggregate_t *aggregate =
            &s_calibration.seconds[second - 1U];
    ESP_LOGI(TAG, "CAL second=%u/600 valid=%u invalid=%u min=%dmV max=%dmV "
            "median=%dmV total_valid=%u total_invalid=%u",
            (unsigned)second, (unsigned)aggregate->valid_samples,
            (unsigned)aggregate->invalid_samples, aggregate->minimum_mv,
            aggregate->maximum_mv, aggregate->median_mv,
            (unsigned)s_calibration.valid_samples,
            (unsigned)s_calibration.invalid_samples);
}

static void sample_once(void)
{
    if (s_direct_state != GP2Y_DIRECT_ARMED || s_cancel_requested ||
            !s_adc_configured) return;
    portENTER_CRITICAL(&s_stats_lock);
    ++s_stats.read_attempts;
    portEXIT_CRITICAL(&s_stats_lock);
    uint64_t cycle_started_us = (uint64_t)esp_timer_get_time();
    gp2y_sample_operations_t operations = {
        .adc_lock = sample_adc_lock,
        .adc_unlock = sample_adc_unlock,
        .set_led_active = sample_set_led,
        .delay_us = sample_delay,
        .read_adc_raw = sample_read_adc_raw,
        .calibrate_adc = sample_calibrate_adc,
        .now_us = sample_now,
        .cancelled = sample_cancelled,
        .context = s_adc_manager,
    };
    gp2y_sample_timing_t timing = {
        .sample_offset_us = GP2Y_SAMPLE_OFFSET_US,
        .led_pulse_us = GP2Y_LED_PULSE_US,
        .sample_delay_tolerance_us = 80U,
        .pulse_width_tolerance_us = 150U,
        .limits = {
            .caution_mv = BOARD_GP2Y1010_ADC_CAUTION_MV,
            .hard_stop_mv = BOARD_GP2Y1010_ADC_HARD_STOP_MV,
            .saturation_raw_min = 4095 -
                    BOARD_GP2Y1010_ADC_SATURATION_MARGIN,
        },
    };
    gp2y_sample_transaction_result_t sample;
    gp2y_sample_outcome_t outcome = gp2y_run_sample_transaction(
            &operations, &timing, &sample);
    uint64_t cycle_elapsed = (uint64_t)esp_timer_get_time() - cycle_started_us;
    record_timing(&sample, cycle_elapsed > UINT32_MAX
            ? UINT32_MAX : (uint32_t)cycle_elapsed);
    if (!control_take()) {
        s_cancel_requested = true;
        (void)force_led_inactive();
        return;
    }
    if (outcome == GP2Y_SAMPLE_CANCELLED) {
        control_give();
        return;
    }
    if (outcome != GP2Y_SAMPLE_OK) {
        portENTER_CRITICAL(&s_stats_lock);
        ++s_stats.error_readings;
        if (outcome == GP2Y_SAMPLE_LOCK_TIMEOUT) ++s_stats.adc_lock_timeouts;
        if (outcome == GP2Y_SAMPLE_ADC_ERROR) ++s_stats.adc_errors;
        if (outcome == GP2Y_SAMPLE_SATURATED) ++s_stats.saturation_readings;
        if (outcome == GP2Y_SAMPLE_HARD_STOP) ++s_stats.hard_stop_readings;
        if (outcome == GP2Y_SAMPLE_TIMING_ERROR) ++s_stats.timing_errors;
        portEXIT_CRITICAL(&s_stats_lock);
        gp2y_direct_state_t fault = GP2Y_ADC_ERROR;
        if (outcome == GP2Y_SAMPLE_SATURATED) fault = GP2Y_ADC_SATURATED;
        if (outcome == GP2Y_SAMPLE_HARD_STOP) fault = GP2Y_ADC_LIMIT;
        set_fault_state(fault, outcome);
        ESP_LOGE(TAG, "sample stopped and disarmed: %s raw=%d Vo=%dmV "
                "sample_delay=%uus pulse=%uus LED=%s",
                gp2y_sample_outcome_name(outcome), sample.raw,
                sample.millivolts, (unsigned)sample.sample_delay_us,
                (unsigned)sample.pulse_width_us,
                sample.led_inactive ? "HIGH" : "ERROR");
        control_give();
        return;
    }

    s_filter_raw[s_filter_next] = sample.raw;
    s_filter_mv[s_filter_next] = sample.millivolts;
    s_filter_next = (s_filter_next + 1U) % GP2Y_FILTER_SAMPLE_COUNT;
    if (s_filter_count < GP2Y_FILTER_SAMPLE_COUNT) ++s_filter_count;
    int filtered_raw = sample.raw;
    int filtered_mv = sample.millivolts;
    int raw_min = sample.raw;
    int raw_max = sample.raw;
    if (s_filter_count >= 3U) {
        gp2y_filter_result_t filtered;
        if (gp2y_filter_samples(s_filter_raw, s_filter_mv, s_filter_count,
                &filtered)) {
            filtered_raw = filtered.raw_average;
            filtered_mv = filtered.millivolts_average;
            raw_min = filtered.raw_min;
            raw_max = filtered.raw_max;
        }
    }
    uint64_t now_us = (uint64_t)esp_timer_get_time();
    s_latest.status = s_voc_valid ? SENSOR_STATUS_VALID :
            SENSOR_STATUS_RAW_UNCALIBRATED;
    s_latest.direct_state = GP2Y_DIRECT_ARMED;
    s_latest.calibration_state = s_calibration_state;
    s_latest.sample_count = s_filter_count;
    s_latest.raw_first = s_filter_raw[0];
    s_latest.raw_min = raw_min;
    s_latest.raw_max = raw_max;
    s_latest.raw_filtered = filtered_raw;
    s_latest.vo_millivolts = filtered_mv;
    s_latest.voc_millivolts = s_voc_millivolts;
    s_latest.delta_millivolts = s_voc_valid
            ? gp2y_delta_millivolts(filtered_mv, s_voc_millivolts) : 0;
    s_latest.last_success_us = now_us;
    s_latest.sample_age_ms = 0U;
    s_latest.saturated = false;
    s_latest.error = false;
    portENTER_CRITICAL(&s_stats_lock);
    ++s_stats.successful_readings;
    s_stats.last_success_us = now_us;
    portEXIT_CRITICAL(&s_stats_lock);

    if (s_calibration.active) {
        bool second_finalized = false;
        (void)gp2y_calibration_record_valid(&s_calibration, now_us,
                filtered_mv, &second_finalized);
        if (second_finalized) log_calibration_second();
        if (s_calibration.completed) {
            s_calibration_state = GP2Y_CAL_STALE;
            s_latest.calibration_state = s_calibration_state;
            log_calibration_summary();
            ESP_LOGW(TAG, "calibration complete; run GP2Y CAL COMMIT after "
                    "reviewing all guards");
        }
    }
    control_give();
}

static void gp2y_sample_task(void *context)
{
    (void)context;
    while (true) {
        if (s_direct_state == GP2Y_DIRECT_ARMED && !s_cancel_requested &&
                !s_watchdog_pause) {
            uint64_t cycle_started_us = (uint64_t)esp_timer_get_time();
            sample_once();
            uint64_t elapsed_us = (uint64_t)esp_timer_get_time() -
                    cycle_started_us;
            uint64_t target_us = GP2Y_CYCLE_MS * UINT64_C(1000);
            if (elapsed_us < target_us) {
                uint64_t remainder_us = target_us - elapsed_us;
                TickType_t remainder_ticks = pdMS_TO_TICKS(
                        (remainder_us + UINT64_C(999)) / UINT64_C(1000));
                if (remainder_ticks > 0) vTaskDelay(remainder_ticks);
                else taskYIELD();
            } else {
                taskYIELD();
            }
        } else {
            (void)force_led_inactive();
            vTaskDelay(pdMS_TO_TICKS(50));
        }
        portENTER_CRITICAL(&s_stats_lock);
        s_stats.task_core = xPortGetCoreID();
        s_stats.task_priority = (unsigned)uxTaskPriorityGet(NULL);
        s_stats.task_stack_hwm_bytes =
                (uint32_t)uxTaskGetStackHighWaterMark(NULL);
        portEXIT_CRITICAL(&s_stats_lock);
    }
}

static void gp2y_command_task(void *context)
{
    (void)context;
    int flags = fcntl(STDIN_FILENO, F_GETFL, 0);
    if (flags >= 0) (void)fcntl(STDIN_FILENO, F_SETFL, flags | O_NONBLOCK);
    gp2y_command_parser_t parser;
    gp2y_command_parser_init(&parser);
    char input[32];
    ESP_LOGI(TAG, "bounded serial command parser ready on console input");
    while (true) {
        ssize_t count = read(STDIN_FILENO, input, sizeof(input));
        if (count > 0) {
            for (ssize_t i = 0; i < count; ++i) {
                gp2y_command_t command = gp2y_command_parser_feed(
                        &parser, input[i]);
                if (command != GP2Y_COMMAND_NONE) {
                    gp2y1010au0f_execute_command(command);
                }
            }
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

bool gp2y1010au0f_start_tasks(int core_id)
{
    if (!s_boot_ready || !s_bench_configured) return false;
    BaseType_t sample_created = xTaskCreatePinnedToCore(gp2y_sample_task,
            "gp2y_acquisition", GP2Y_SAMPLE_TASK_STACK, NULL, 6, NULL, core_id);
    BaseType_t command_created = xTaskCreatePinnedToCore(gp2y_command_task,
            "gp2y_console", GP2Y_COMMAND_TASK_STACK, NULL, 4, NULL, core_id);
    if (sample_created != pdPASS || command_created != pdPASS) {
        ESP_LOGE(TAG, "GP2Y task creation failed sample=%ld command=%ld",
                (long)sample_created, (long)command_created);
        return false;
    }
    return true;
}

void gp2y1010au0f_set_runtime_progress(
        const gp2y_runtime_progress_t *progress)
{
    if (progress == NULL || !control_take()) return;
    s_runtime_progress = *progress;
    control_give();
}

void gp2y1010au0f_get_reading(gp2y1010au0f_reading_t *reading)
{
    if (reading == NULL) return;
    memset(reading, 0, sizeof(*reading));
    if (!control_take()) {
        reading->status = SENSOR_STATUS_ADC_ERROR;
        reading->direct_state = GP2Y_ADC_ERROR;
        reading->error = true;
        return;
    }
    *reading = s_latest;
    reading->direct_state = s_direct_state;
    reading->direct_bench_mode = s_direct_bench_mode;
    uint64_t now_us = (uint64_t)esp_timer_get_time();
    if (reading->last_success_us > 0U && now_us >= reading->last_success_us) {
        uint64_t age_us = now_us - reading->last_success_us;
        reading->sample_age_ms = age_us / 1000U > UINT32_MAX
                ? UINT32_MAX : (uint32_t)(age_us / 1000U);
        if (s_direct_state == GP2Y_DIRECT_ARMED && age_us > GP2Y_STALE_AFTER_US) {
            reading->status = SENSOR_STATUS_STALE;
            reading->calibration_state = GP2Y_CAL_STALE;
        }
    }
    control_give();
}

void gp2y1010au0f_get_stats(gp2y1010au0f_stats_t *stats)
{
    if (stats == NULL) return;
    portENTER_CRITICAL(&s_stats_lock);
    *stats = s_stats;
    portEXIT_CRITICAL(&s_stats_lock);
    if (stats->sample_delay_min_us == UINT32_MAX)
        stats->sample_delay_min_us = 0U;
    if (stats->pulse_width_min_us == UINT32_MAX)
        stats->pulse_width_min_us = 0U;
}
