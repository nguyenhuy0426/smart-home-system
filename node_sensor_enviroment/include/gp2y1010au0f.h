#ifndef GP2Y1010AU0F_H
#define GP2Y1010AU0F_H

#include "adc_reader.h"
#include "gp2y_bench.h"
#include "sensor_status.h"

#include "driver/gpio.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef struct {
    uint32_t bme680_cycles;
    uint32_t mq7_cycles;
    uint32_t display_cycles;
    uint32_t telemetry_cycles;
    uint32_t watchdog_feeds;
    uint32_t reset_count;
    uint32_t watchdog_reset_count;
    uint32_t panic_count;
    uint32_t brownout_count;
} gp2y_runtime_progress_t;

typedef struct {
    sensor_status_t status;
    gp2y_direct_state_t direct_state;
    gp2y_calibration_state_t calibration_state;
    size_t sample_count;
    int raw_first;
    int raw_min;
    int raw_max;
    int raw_filtered;
    int vo_millivolts;
    int voc_millivolts;
    int delta_millivolts;
    bool direct_bench_mode;
    bool saturated;
    bool error;
    uint64_t last_success_us;
    uint32_t sample_age_ms;
} gp2y1010au0f_reading_t;

typedef struct {
    uint32_t read_attempts;
    uint32_t sample_cycles;
    uint32_t successful_readings;
    uint32_t error_readings;
    uint32_t saturation_readings;
    uint32_t hard_stop_readings;
    uint32_t timing_errors;
    uint32_t led_errors;
    uint32_t adc_errors;
    uint32_t adc_lock_timeouts;
    uint32_t arm_requests;
    uint32_t arm_successes;
    uint32_t disarm_requests;
    uint32_t parser_errors;
    uint32_t sample_delay_min_us;
    uint32_t sample_delay_max_us;
    uint32_t pulse_width_min_us;
    uint32_t pulse_width_max_us;
    uint32_t sample_cycle_max_us;
    uint32_t task_stack_hwm_bytes;
    int task_core;
    unsigned task_priority;
    int precheck_raw_min;
    int precheck_raw_max;
    int precheck_raw_average;
    int precheck_millivolts;
    uint64_t last_success_us;
} gp2y1010au0f_stats_t;

/* Must be the first application action on every boot. Configures only GPIO4
 * and drives the active-low LED HIGH; ADC GPIO5 remains unconfigured. */
bool gp2y1010au0f_boot_disarm(gpio_num_t led_pin);

/* Binds the shared ADC1 manager and optional stored Voc after boot. This does
 * not configure or sample GPIO5 and never restores an armed state. */
bool gp2y1010au0f_configure_direct_bench(gpio_num_t adc_gpio,
                                        adc_manager_t *adc_manager,
                                        adc_channel_t channel,
                                        bool direct_bench_mode,
                                        bool nvs_ready,
                                        bool stored_voc_valid,
                                        int stored_voc_millivolts);

bool gp2y1010au0f_start_tasks(int core_id);
bool gp2y1010au0f_direct_arm(void);
void gp2y1010au0f_direct_disarm(void);
bool gp2y1010au0f_calibration_start(void);
void gp2y1010au0f_calibration_abort(void);
bool gp2y1010au0f_calibration_commit(void);
void gp2y1010au0f_execute_command(gp2y_command_t command);
void gp2y1010au0f_set_runtime_progress(
        const gp2y_runtime_progress_t *progress);
void gp2y1010au0f_get_reading(gp2y1010au0f_reading_t *reading);
void gp2y1010au0f_get_stats(gp2y1010au0f_stats_t *stats);
bool gp2y1010au0f_led_is_inactive(void);
void gp2y1010au0f_watchdog_pause(bool pause);

#endif
