#ifndef GP2Y_BENCH_H
#define GP2Y_BENCH_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define GP2Y_COMMAND_MAX_CHARS 31U
#define GP2Y_CALIBRATION_SECONDS 600U
#define GP2Y_CALIBRATION_MIN_VALID_SECONDS 540U
#define GP2Y_CALIBRATION_SAMPLES_PER_SECOND_MAX 128U

typedef enum {
    GP2Y_DIRECT_DISARMED = 0,
    GP2Y_DIRECT_ARMED,
    GP2Y_ADC_LIMIT,
    GP2Y_ADC_SATURATED,
    GP2Y_ADC_ERROR,
} gp2y_direct_state_t;

typedef enum {
    GP2Y_CAL_UNCALIBRATED = 0,
    GP2Y_CAL_CALIBRATING,
    GP2Y_CAL_CALIBRATED,
    GP2Y_CAL_STALE,
} gp2y_calibration_state_t;

typedef enum {
    GP2Y_COMMAND_NONE = 0,
    GP2Y_COMMAND_STATUS,
    GP2Y_COMMAND_DIRECT_ARM,
    GP2Y_COMMAND_DIRECT_DISARM,
    GP2Y_COMMAND_CAL_START,
    GP2Y_COMMAND_CAL_STATUS,
    GP2Y_COMMAND_CAL_COMMIT,
    GP2Y_COMMAND_CAL_ABORT,
    GP2Y_COMMAND_UNKNOWN,
    GP2Y_COMMAND_OVERSIZED,
} gp2y_command_t;

typedef struct {
    char line[GP2Y_COMMAND_MAX_CHARS + 1U];
    size_t length;
    bool discarding;
    bool saw_carriage_return;
} gp2y_command_parser_t;

typedef enum {
    GP2Y_ADC_ACCEPT = 0,
    GP2Y_ADC_CAUTION,
    GP2Y_ADC_HARD_STOP,
    GP2Y_ADC_SATURATION,
    GP2Y_ADC_INVALID,
} gp2y_adc_evaluation_t;

typedef struct {
    int caution_mv;
    int hard_stop_mv;
    int saturation_raw_min;
} gp2y_adc_limits_t;

typedef enum {
    GP2Y_SAMPLE_OK = 0,
    GP2Y_SAMPLE_CANCELLED,
    GP2Y_SAMPLE_LOCK_TIMEOUT,
    GP2Y_SAMPLE_GPIO_ERROR,
    GP2Y_SAMPLE_ADC_ERROR,
    GP2Y_SAMPLE_HARD_STOP,
    GP2Y_SAMPLE_SATURATED,
    GP2Y_SAMPLE_TIMING_ERROR,
} gp2y_sample_outcome_t;

typedef struct {
    uint32_t sample_offset_us;
    uint32_t led_pulse_us;
    uint32_t sample_delay_tolerance_us;
    uint32_t pulse_width_tolerance_us;
    gp2y_adc_limits_t limits;
} gp2y_sample_timing_t;

typedef struct {
    bool (*adc_lock)(void *context);
    void (*adc_unlock)(void *context);
    bool (*set_led_active)(void *context, bool active);
    void (*delay_us)(void *context, uint32_t delay_us);
    bool (*read_adc_raw)(void *context, int *raw);
    bool (*calibrate_adc)(void *context, int raw, int *millivolts);
    uint64_t (*now_us)(void *context);
    bool (*cancelled)(void *context);
    void *context;
} gp2y_sample_operations_t;

typedef struct {
    gp2y_sample_outcome_t outcome;
    int raw;
    int millivolts;
    uint32_t sample_delay_us;
    uint32_t pulse_width_us;
    bool adc_locked;
    bool adc_unlocked;
    bool led_cleanup_attempted;
    bool led_inactive;
} gp2y_sample_transaction_result_t;

typedef enum {
    GP2Y_CAL_INVALID_ADC = 0,
    GP2Y_CAL_INVALID_SATURATION,
    GP2Y_CAL_INVALID_HARD_STOP,
    GP2Y_CAL_INVALID_TIMING,
    GP2Y_CAL_INVALID_LOCK_TIMEOUT,
} gp2y_calibration_invalid_reason_t;

typedef struct {
    uint16_t valid_samples;
    uint16_t invalid_samples;
    int minimum_mv;
    int maximum_mv;
    int median_mv;
} gp2y_second_aggregate_t;

typedef struct {
    uint32_t valid_samples;
    uint32_t invalid_samples;
    uint16_t valid_seconds;
    uint16_t invalid_seconds;
    int minimum_mv;
    int maximum_mv;
    double mean_mv;
    int median_mv;
    int percentile_5_mv;
    int percentile_10_mv;
    int percentile_90_mv;
    int percentile_95_mv;
    double standard_deviation_mv;
    int mad_mv;
    int first_minute_median_mv;
    int last_minute_median_mv;
    int drift_mv;
    int candidate_voc_mv;
    uint32_t adc_errors;
    uint32_t saturation_count;
    uint32_t hard_stop_count;
    uint32_t timing_failures;
    uint32_t lock_timeouts;
} gp2y_calibration_summary_t;

typedef struct {
    gp2y_second_aggregate_t seconds[GP2Y_CALIBRATION_SECONDS];
    int current_values[GP2Y_CALIBRATION_SAMPLES_PER_SECOND_MAX];
    uint16_t current_value_count;
    uint16_t current_invalid_count;
    uint16_t current_second;
    uint64_t started_us;
    uint32_t valid_samples;
    uint32_t invalid_samples;
    uint32_t adc_errors;
    uint32_t saturation_count;
    uint32_t hard_stop_count;
    uint32_t timing_failures;
    uint32_t lock_timeouts;
    int minimum_mv;
    int maximum_mv;
    bool active;
    bool completed;
    gp2y_calibration_summary_t summary;
} gp2y_calibration_accumulator_t;

typedef struct {
    char value[16];
    char meta[16];
    char mode[16];
} gp2y_ui_text_t;

const char *gp2y_direct_state_name(gp2y_direct_state_t state);
const char *gp2y_calibration_state_name(gp2y_calibration_state_t state);
const char *gp2y_sample_outcome_name(gp2y_sample_outcome_t outcome);
gp2y_direct_state_t gp2y_direct_state_on_boot(void);
gp2y_direct_state_t gp2y_direct_state_after_precheck(
        gp2y_adc_evaluation_t evaluation);
gp2y_direct_state_t gp2y_direct_state_after_disarm(void);
void gp2y_format_ui_text(gp2y_direct_state_t direct_state,
                         gp2y_calibration_state_t calibration_state,
                         bool has_sample,
                         bool sample_stale,
                         int vo_millivolts,
                         int delta_millivolts,
                         uint32_t sample_age_ms,
                         gp2y_ui_text_t *text);

void gp2y_command_parser_init(gp2y_command_parser_t *parser);
gp2y_command_t gp2y_command_parser_feed(gp2y_command_parser_t *parser,
                                        char character);
gp2y_command_t gp2y_command_parse(const char *line, size_t length);

gp2y_adc_evaluation_t gp2y_evaluate_adc(int raw_min,
                                        int raw_max,
                                        int raw_average,
                                        int millivolts,
                                        const gp2y_adc_limits_t *limits);
int gp2y_delta_millivolts(int vo_millivolts, int voc_millivolts);

gp2y_sample_outcome_t gp2y_run_sample_transaction(
        const gp2y_sample_operations_t *operations,
        const gp2y_sample_timing_t *timing,
        gp2y_sample_transaction_result_t *result);

void gp2y_calibration_reset(gp2y_calibration_accumulator_t *calibration);
bool gp2y_calibration_start(gp2y_calibration_accumulator_t *calibration,
                            uint64_t now_us);
bool gp2y_calibration_record_valid(
        gp2y_calibration_accumulator_t *calibration,
        uint64_t now_us,
        int vo_millivolts,
        bool *second_finalized);
bool gp2y_calibration_record_invalid(
        gp2y_calibration_accumulator_t *calibration,
        uint64_t now_us,
        gp2y_calibration_invalid_reason_t reason,
        bool *second_finalized);
bool gp2y_calibration_tick(gp2y_calibration_accumulator_t *calibration,
                           uint64_t now_us,
                           bool *second_finalized);
bool gp2y_calibration_has_enough_data(
        const gp2y_calibration_accumulator_t *calibration);

#endif
