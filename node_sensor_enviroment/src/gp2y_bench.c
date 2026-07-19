#include "gp2y_bench.h"

#include <limits.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#define GP2Y_MICROSECONDS_PER_SECOND UINT64_C(1000000)

static void insertion_sort(int *values, size_t count)
{
    for (size_t i = 1; i < count; ++i) {
        int value = values[i];
        size_t position = i;
        while (position > 0 && values[position - 1] > value) {
            values[position] = values[position - 1];
            --position;
        }
        values[position] = value;
    }
}

static int median_sorted(const int *values, size_t count)
{
    if (values == NULL || count == 0) return 0;
    if ((count & 1U) != 0U) return values[count / 2U];
    int64_t sum = (int64_t)values[count / 2U - 1U] + values[count / 2U];
    return (int)((sum + 1) / 2);
}

static int percentile_sorted(const int *values, size_t count,
                             unsigned percentile)
{
    if (values == NULL || count == 0 || percentile > 100U) return 0;
    size_t index = ((count - 1U) * percentile + 50U) / 100U;
    return values[index];
}

const char *gp2y_direct_state_name(gp2y_direct_state_t state)
{
    switch (state) {
    case GP2Y_DIRECT_DISARMED: return "DIRECT_DISARMED";
    case GP2Y_DIRECT_ARMED: return "DIRECT_ARMED";
    case GP2Y_ADC_LIMIT: return "ADC_LIMIT";
    case GP2Y_ADC_SATURATED: return "ADC_SATURATED";
    case GP2Y_ADC_ERROR: return "ADC_ERROR";
    default: return "ADC_ERROR";
    }
}

const char *gp2y_calibration_state_name(gp2y_calibration_state_t state)
{
    switch (state) {
    case GP2Y_CAL_UNCALIBRATED: return "UNCALIBRATED";
    case GP2Y_CAL_CALIBRATING: return "CALIBRATING";
    case GP2Y_CAL_CALIBRATED: return "CALIBRATED";
    case GP2Y_CAL_STALE: return "STALE";
    default: return "STALE";
    }
}

const char *gp2y_sample_outcome_name(gp2y_sample_outcome_t outcome)
{
    switch (outcome) {
    case GP2Y_SAMPLE_OK: return "ok";
    case GP2Y_SAMPLE_CANCELLED: return "cancelled";
    case GP2Y_SAMPLE_LOCK_TIMEOUT: return "adc_lock_timeout";
    case GP2Y_SAMPLE_GPIO_ERROR: return "gpio_error";
    case GP2Y_SAMPLE_ADC_ERROR: return "adc_error";
    case GP2Y_SAMPLE_HARD_STOP: return "adc_hard_stop";
    case GP2Y_SAMPLE_SATURATED: return "adc_saturated";
    case GP2Y_SAMPLE_TIMING_ERROR: return "timing_error";
    default: return "adc_error";
    }
}

gp2y_direct_state_t gp2y_direct_state_on_boot(void)
{
    return GP2Y_DIRECT_DISARMED;
}

gp2y_direct_state_t gp2y_direct_state_after_precheck(
        gp2y_adc_evaluation_t evaluation)
{
    switch (evaluation) {
    case GP2Y_ADC_ACCEPT:
    case GP2Y_ADC_CAUTION: return GP2Y_DIRECT_ARMED;
    case GP2Y_ADC_HARD_STOP: return GP2Y_ADC_LIMIT;
    case GP2Y_ADC_SATURATION: return GP2Y_ADC_SATURATED;
    case GP2Y_ADC_INVALID: return GP2Y_ADC_ERROR;
    default: return GP2Y_ADC_ERROR;
    }
}

gp2y_direct_state_t gp2y_direct_state_after_disarm(void)
{
    return GP2Y_DIRECT_DISARMED;
}

void gp2y_format_ui_text(gp2y_direct_state_t direct_state,
                         gp2y_calibration_state_t calibration_state,
                         bool has_sample,
                         bool sample_stale,
                         int vo_millivolts,
                         int delta_millivolts,
                         uint32_t sample_age_ms,
                         gp2y_ui_text_t *text)
{
    if (text == NULL) return;
    memset(text, 0, sizeof(*text));
    if (direct_state == GP2Y_ADC_LIMIT) {
        (void)snprintf(text->value, sizeof(text->value), "LIMIT");
        (void)snprintf(text->meta, sizeof(text->meta), "ADC LIMIT");
    } else if (direct_state == GP2Y_ADC_SATURATED) {
        (void)snprintf(text->value, sizeof(text->value), "SAT");
        (void)snprintf(text->meta, sizeof(text->meta), "ADC SAT");
    } else if (direct_state == GP2Y_ADC_ERROR) {
        (void)snprintf(text->value, sizeof(text->value), "ERROR");
        (void)snprintf(text->meta, sizeof(text->meta), "ADC ERROR");
    } else if (sample_stale) {
        (void)snprintf(text->value, sizeof(text->value), "STALE");
        (void)snprintf(text->meta, sizeof(text->meta), "%uMS",
                (unsigned)sample_age_ms);
    } else if (has_sample) {
        (void)snprintf(text->value, sizeof(text->value), "Vo:%d",
                vo_millivolts);
        if (calibration_state == GP2Y_CAL_CALIBRATED) {
            (void)snprintf(text->meta, sizeof(text->meta), "dV:%d",
                    delta_millivolts);
        } else {
            (void)snprintf(text->meta, sizeof(text->meta), "UNCAL");
        }
    } else {
        (void)snprintf(text->value, sizeof(text->value), "---");
        (void)snprintf(text->meta, sizeof(text->meta), "%s",
                direct_state == GP2Y_DIRECT_DISARMED ? "DISARM" : "NO DATA");
    }
    (void)snprintf(text->mode, sizeof(text->mode), "%s",
            calibration_state == GP2Y_CAL_CALIBRATED ? "DIRECT CAL" :
            (calibration_state == GP2Y_CAL_CALIBRATING
                    ? "CALIBRATING" : "UNCAL DIRECT"));
}

void gp2y_command_parser_init(gp2y_command_parser_t *parser)
{
    if (parser != NULL) memset(parser, 0, sizeof(*parser));
}

gp2y_command_t gp2y_command_parse(const char *line, size_t length)
{
    static const struct {
        const char *text;
        gp2y_command_t command;
    } commands[] = {
        {"GP2Y STATUS", GP2Y_COMMAND_STATUS},
        {"GP2Y DIRECT ARM", GP2Y_COMMAND_DIRECT_ARM},
        {"GP2Y DIRECT DISARM", GP2Y_COMMAND_DIRECT_DISARM},
        {"GP2Y CAL START", GP2Y_COMMAND_CAL_START},
        {"GP2Y CAL STATUS", GP2Y_COMMAND_CAL_STATUS},
        {"GP2Y CAL COMMIT", GP2Y_COMMAND_CAL_COMMIT},
        {"GP2Y CAL ABORT", GP2Y_COMMAND_CAL_ABORT},
    };
    if (line == NULL || length == 0U) return GP2Y_COMMAND_UNKNOWN;
    if (length > GP2Y_COMMAND_MAX_CHARS) return GP2Y_COMMAND_OVERSIZED;
    for (size_t i = 0; i < sizeof(commands) / sizeof(commands[0]); ++i) {
        size_t expected = strlen(commands[i].text);
        if (length == expected && memcmp(line, commands[i].text, length) == 0) {
            return commands[i].command;
        }
    }
    return GP2Y_COMMAND_UNKNOWN;
}

gp2y_command_t gp2y_command_parser_feed(gp2y_command_parser_t *parser,
                                        char character)
{
    if (parser == NULL) return GP2Y_COMMAND_UNKNOWN;
    if (character == '\r' || character == '\n') {
        if (character == '\n' && parser->saw_carriage_return) {
            parser->saw_carriage_return = false;
            return GP2Y_COMMAND_NONE;
        }
        parser->saw_carriage_return = character == '\r';
        if (parser->discarding) {
            gp2y_command_parser_init(parser);
            parser->saw_carriage_return = character == '\r';
            return GP2Y_COMMAND_OVERSIZED;
        }
        if (parser->length == 0U) return GP2Y_COMMAND_NONE;
        gp2y_command_t command = gp2y_command_parse(parser->line, parser->length);
        parser->length = 0U;
        parser->line[0] = '\0';
        return command;
    }
    parser->saw_carriage_return = false;
    if (parser->discarding) return GP2Y_COMMAND_NONE;
    if (parser->length >= GP2Y_COMMAND_MAX_CHARS) {
        parser->discarding = true;
        parser->length = 0U;
        parser->line[0] = '\0';
        return GP2Y_COMMAND_NONE;
    }
    parser->line[parser->length++] = character;
    parser->line[parser->length] = '\0';
    return GP2Y_COMMAND_NONE;
}

gp2y_adc_evaluation_t gp2y_evaluate_adc(int raw_min,
                                        int raw_max,
                                        int raw_average,
                                        int millivolts,
                                        const gp2y_adc_limits_t *limits)
{
    if (limits == NULL || raw_min < 0 || raw_max < raw_min ||
            raw_average < raw_min || raw_average > raw_max || millivolts < 0 ||
            limits->caution_mv <= 0 ||
            limits->hard_stop_mv < limits->caution_mv ||
            limits->saturation_raw_min <= 0) {
        return GP2Y_ADC_INVALID;
    }
    if (raw_max >= limits->saturation_raw_min) return GP2Y_ADC_SATURATION;
    if (millivolts >= limits->hard_stop_mv) return GP2Y_ADC_HARD_STOP;
    if (millivolts >= limits->caution_mv) return GP2Y_ADC_CAUTION;
    return GP2Y_ADC_ACCEPT;
}

int gp2y_delta_millivolts(int vo_millivolts, int voc_millivolts)
{
    if (vo_millivolts <= voc_millivolts) return 0;
    return vo_millivolts - voc_millivolts;
}

gp2y_sample_outcome_t gp2y_run_sample_transaction(
        const gp2y_sample_operations_t *operations,
        const gp2y_sample_timing_t *timing,
        gp2y_sample_transaction_result_t *result)
{
    if (result != NULL) memset(result, 0, sizeof(*result));
    if (operations == NULL || timing == NULL || result == NULL ||
            operations->adc_lock == NULL || operations->adc_unlock == NULL ||
            operations->set_led_active == NULL || operations->delay_us == NULL ||
            operations->read_adc_raw == NULL ||
            operations->calibrate_adc == NULL || operations->now_us == NULL ||
            timing->sample_offset_us == 0U ||
            timing->led_pulse_us < timing->sample_offset_us) {
        return GP2Y_SAMPLE_ADC_ERROR;
    }

    gp2y_sample_outcome_t outcome = GP2Y_SAMPLE_ADC_ERROR;
    uint64_t activated_us = 0;
    uint64_t sample_started_us = 0;
    uint64_t led_inactive_us = 0;
    bool led_activated = false;
    bool normal_pulse = false;

    if (!operations->set_led_active(operations->context, false)) {
        outcome = GP2Y_SAMPLE_GPIO_ERROR;
        goto cleanup;
    }
    if (operations->cancelled != NULL &&
            operations->cancelled(operations->context)) {
        outcome = GP2Y_SAMPLE_CANCELLED;
        goto cleanup;
    }
    if (!operations->adc_lock(operations->context)) {
        outcome = GP2Y_SAMPLE_LOCK_TIMEOUT;
        goto cleanup;
    }
    result->adc_locked = true;
    if (!operations->set_led_active(operations->context, true)) {
        outcome = GP2Y_SAMPLE_GPIO_ERROR;
        goto cleanup;
    }
    activated_us = operations->now_us(operations->context);
    led_activated = true;
    operations->delay_us(operations->context, timing->sample_offset_us);
    if (operations->cancelled != NULL &&
            operations->cancelled(operations->context)) {
        outcome = GP2Y_SAMPLE_CANCELLED;
        goto cleanup;
    }
    sample_started_us = operations->now_us(operations->context);
    if (!operations->read_adc_raw(operations->context, &result->raw)) {
        outcome = GP2Y_SAMPLE_ADC_ERROR;
        goto cleanup;
    }
    normal_pulse = true;
    outcome = GP2Y_SAMPLE_OK;

cleanup:
    if (normal_pulse && led_activated) {
        uint64_t elapsed_us = operations->now_us(operations->context) - activated_us;
        if (elapsed_us < timing->led_pulse_us) {
            operations->delay_us(operations->context,
                    (uint32_t)(timing->led_pulse_us - elapsed_us));
        }
    }
    result->led_cleanup_attempted = true;
    result->led_inactive = operations->set_led_active(
            operations->context, false);
    if (led_activated) {
        /* Measure the active-low pulse at the completed HIGH readback.
         * Calibration and mutex release occur below, after the optical pulse. */
        led_inactive_us = operations->now_us(operations->context);
    }
    if (normal_pulse && outcome == GP2Y_SAMPLE_OK) {
        if (!operations->calibrate_adc(operations->context, result->raw,
                &result->millivolts)) {
            outcome = GP2Y_SAMPLE_ADC_ERROR;
        } else {
            gp2y_adc_evaluation_t evaluation = gp2y_evaluate_adc(
                    result->raw, result->raw, result->raw,
                    result->millivolts, &timing->limits);
            if (evaluation == GP2Y_ADC_SATURATION) {
                outcome = GP2Y_SAMPLE_SATURATED;
            } else if (evaluation == GP2Y_ADC_HARD_STOP) {
                outcome = GP2Y_SAMPLE_HARD_STOP;
            } else if (evaluation == GP2Y_ADC_INVALID) {
                outcome = GP2Y_SAMPLE_ADC_ERROR;
            }
        }
    }
    if (result->adc_locked) {
        operations->adc_unlock(operations->context);
        result->adc_unlocked = true;
    }
    if (!result->led_inactive) outcome = GP2Y_SAMPLE_GPIO_ERROR;

    if (led_activated) {
        uint64_t sample_delay = sample_started_us >= activated_us
                ? sample_started_us - activated_us : 0U;
        uint64_t pulse_width = led_inactive_us >= activated_us
                ? led_inactive_us - activated_us : 0U;
        result->sample_delay_us = sample_delay > UINT32_MAX
                ? UINT32_MAX : (uint32_t)sample_delay;
        result->pulse_width_us = pulse_width > UINT32_MAX
                ? UINT32_MAX : (uint32_t)pulse_width;
        if (outcome == GP2Y_SAMPLE_OK &&
                (result->sample_delay_us < timing->sample_offset_us ||
                 result->sample_delay_us > timing->sample_offset_us +
                         timing->sample_delay_tolerance_us ||
                 result->pulse_width_us < timing->led_pulse_us ||
                 result->pulse_width_us > timing->led_pulse_us +
                         timing->pulse_width_tolerance_us)) {
            outcome = GP2Y_SAMPLE_TIMING_ERROR;
        }
    }
    result->outcome = outcome;
    return outcome;
}

void gp2y_calibration_reset(gp2y_calibration_accumulator_t *calibration)
{
    if (calibration == NULL) return;
    memset(calibration, 0, sizeof(*calibration));
    calibration->minimum_mv = INT_MAX;
    calibration->maximum_mv = INT_MIN;
}

bool gp2y_calibration_start(gp2y_calibration_accumulator_t *calibration,
                            uint64_t now_us)
{
    if (calibration == NULL) return false;
    gp2y_calibration_reset(calibration);
    calibration->started_us = now_us;
    calibration->active = true;
    return true;
}

static void finalize_second(gp2y_calibration_accumulator_t *calibration)
{
    if (calibration->current_second >= GP2Y_CALIBRATION_SECONDS) return;
    gp2y_second_aggregate_t *aggregate =
            &calibration->seconds[calibration->current_second];
    aggregate->valid_samples = calibration->current_value_count;
    aggregate->invalid_samples = calibration->current_invalid_count;
    if (calibration->current_value_count > 0U) {
        int sorted[GP2Y_CALIBRATION_SAMPLES_PER_SECOND_MAX];
        memcpy(sorted, calibration->current_values,
                calibration->current_value_count * sizeof(sorted[0]));
        insertion_sort(sorted, calibration->current_value_count);
        aggregate->minimum_mv = sorted[0];
        aggregate->maximum_mv = sorted[calibration->current_value_count - 1U];
        aggregate->median_mv = median_sorted(
                sorted, calibration->current_value_count);
    }
    calibration->current_value_count = 0U;
    calibration->current_invalid_count = 0U;
    ++calibration->current_second;
}

static void compute_summary(gp2y_calibration_accumulator_t *calibration)
{
    gp2y_calibration_summary_t *summary = &calibration->summary;
    memset(summary, 0, sizeof(*summary));
    summary->valid_samples = calibration->valid_samples;
    summary->invalid_samples = calibration->invalid_samples;
    summary->minimum_mv = calibration->minimum_mv == INT_MAX
            ? 0 : calibration->minimum_mv;
    summary->maximum_mv = calibration->maximum_mv == INT_MIN
            ? 0 : calibration->maximum_mv;
    summary->adc_errors = calibration->adc_errors;
    summary->saturation_count = calibration->saturation_count;
    summary->hard_stop_count = calibration->hard_stop_count;
    summary->timing_failures = calibration->timing_failures;
    summary->lock_timeouts = calibration->lock_timeouts;

    int medians[GP2Y_CALIBRATION_SECONDS];
    int first_minute[60];
    int last_minute[60];
    size_t median_count = 0U;
    size_t first_count = 0U;
    size_t last_count = 0U;
    double sum = 0.0;
    for (size_t i = 0; i < GP2Y_CALIBRATION_SECONDS; ++i) {
        const gp2y_second_aggregate_t *aggregate = &calibration->seconds[i];
        if (aggregate->valid_samples > 0U) {
            medians[median_count++] = aggregate->median_mv;
            sum += aggregate->median_mv;
            if (i < 60U) first_minute[first_count++] = aggregate->median_mv;
            if (i >= GP2Y_CALIBRATION_SECONDS - 60U) {
                last_minute[last_count++] = aggregate->median_mv;
            }
        } else {
            ++summary->invalid_seconds;
        }
    }
    summary->valid_seconds = (uint16_t)median_count;
    if (median_count == 0U) return;
    insertion_sort(medians, median_count);
    insertion_sort(first_minute, first_count);
    insertion_sort(last_minute, last_count);
    summary->mean_mv = sum / (double)median_count;
    summary->median_mv = median_sorted(medians, median_count);
    summary->percentile_5_mv = percentile_sorted(medians, median_count, 5U);
    summary->percentile_10_mv = percentile_sorted(medians, median_count, 10U);
    summary->percentile_90_mv = percentile_sorted(medians, median_count, 90U);
    summary->percentile_95_mv = percentile_sorted(medians, median_count, 95U);
    summary->candidate_voc_mv = summary->median_mv;
    summary->first_minute_median_mv = median_sorted(first_minute, first_count);
    summary->last_minute_median_mv = median_sorted(last_minute, last_count);
    summary->drift_mv = summary->last_minute_median_mv -
            summary->first_minute_median_mv;

    double squared_sum = 0.0;
    int deviations[GP2Y_CALIBRATION_SECONDS];
    for (size_t i = 0; i < median_count; ++i) {
        double difference = medians[i] - summary->mean_mv;
        squared_sum += difference * difference;
        int deviation = medians[i] - summary->median_mv;
        deviations[i] = deviation < 0 ? -deviation : deviation;
    }
    summary->standard_deviation_mv = sqrt(squared_sum / (double)median_count);
    insertion_sort(deviations, median_count);
    summary->mad_mv = median_sorted(deviations, median_count);
}

static bool advance_time(gp2y_calibration_accumulator_t *calibration,
                         uint64_t now_us,
                         bool *second_finalized)
{
    if (second_finalized != NULL) *second_finalized = false;
    if (calibration == NULL || !calibration->active ||
            now_us < calibration->started_us) {
        return false;
    }
    uint64_t elapsed_seconds = (now_us - calibration->started_us) /
            GP2Y_MICROSECONDS_PER_SECOND;
    uint16_t target_second = elapsed_seconds >= GP2Y_CALIBRATION_SECONDS
            ? GP2Y_CALIBRATION_SECONDS : (uint16_t)elapsed_seconds;
    if (target_second > calibration->current_second + 1U) {
        calibration->timing_failures +=
                target_second - calibration->current_second - 1U;
    }
    while (calibration->current_second < target_second) {
        finalize_second(calibration);
        if (second_finalized != NULL) *second_finalized = true;
    }
    if (calibration->current_second >= GP2Y_CALIBRATION_SECONDS) {
        calibration->active = false;
        calibration->completed = true;
        compute_summary(calibration);
    }
    return true;
}

bool gp2y_calibration_record_valid(
        gp2y_calibration_accumulator_t *calibration,
        uint64_t now_us,
        int vo_millivolts,
        bool *second_finalized)
{
    if (!advance_time(calibration, now_us, second_finalized) ||
            !calibration->active || vo_millivolts < 0) {
        return false;
    }
    if (calibration->current_value_count >=
            GP2Y_CALIBRATION_SAMPLES_PER_SECOND_MAX) {
        ++calibration->invalid_samples;
        ++calibration->current_invalid_count;
        ++calibration->timing_failures;
        return false;
    }
    calibration->current_values[calibration->current_value_count++] =
            vo_millivolts;
    ++calibration->valid_samples;
    if (vo_millivolts < calibration->minimum_mv)
        calibration->minimum_mv = vo_millivolts;
    if (vo_millivolts > calibration->maximum_mv)
        calibration->maximum_mv = vo_millivolts;
    return true;
}

bool gp2y_calibration_record_invalid(
        gp2y_calibration_accumulator_t *calibration,
        uint64_t now_us,
        gp2y_calibration_invalid_reason_t reason,
        bool *second_finalized)
{
    if (!advance_time(calibration, now_us, second_finalized) ||
            !calibration->active) {
        return false;
    }
    ++calibration->invalid_samples;
    ++calibration->current_invalid_count;
    switch (reason) {
    case GP2Y_CAL_INVALID_ADC: ++calibration->adc_errors; break;
    case GP2Y_CAL_INVALID_SATURATION: ++calibration->saturation_count; break;
    case GP2Y_CAL_INVALID_HARD_STOP: ++calibration->hard_stop_count; break;
    case GP2Y_CAL_INVALID_TIMING: ++calibration->timing_failures; break;
    case GP2Y_CAL_INVALID_LOCK_TIMEOUT: ++calibration->lock_timeouts; break;
    default: ++calibration->adc_errors; break;
    }
    return true;
}

bool gp2y_calibration_tick(gp2y_calibration_accumulator_t *calibration,
                           uint64_t now_us,
                           bool *second_finalized)
{
    return advance_time(calibration, now_us, second_finalized);
}

bool gp2y_calibration_has_enough_data(
        const gp2y_calibration_accumulator_t *calibration)
{
    return calibration != NULL && calibration->completed &&
            calibration->summary.valid_seconds >=
                    GP2Y_CALIBRATION_MIN_VALID_SECONDS &&
            calibration->summary.valid_samples > 0U;
}
