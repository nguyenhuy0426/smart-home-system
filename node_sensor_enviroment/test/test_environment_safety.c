#include "adc_sample_math.h"
#include "bme680_status.h"
#include "bme68x_defs.h"
#include "environment_capability_descriptor.h"
#include "environment_sensor_pipeline.h"
#include "gp2y_bench.h"
#include "gp2y_calibration_store.h"
#include "gp2y_sample_filter.h"
#include "mq7_conversion.h"
#include "mq7_cycle.h"
#include "provisioning_parser.h"
#include "sensor_status.h"

#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    uint64_t now_us;
    bool lock_succeeds;
    bool read_succeeds;
    bool led_succeeds;
    bool cancelled;
    int raw;
    int millivolts;
    unsigned lock_calls;
    unsigned unlock_calls;
    unsigned led_inactive_calls;
    uint32_t calibration_delay_us;
    uint32_t unlock_delay_us;
    bool locked_during_read;
} sample_mock_t;

static bool sample_mock_lock(void *context)
{
    sample_mock_t *mock = context;
    ++mock->lock_calls;
    return mock->lock_succeeds;
}

static void sample_mock_unlock(void *context)
{
    sample_mock_t *mock = context;
    ++mock->unlock_calls;
    mock->now_us += mock->unlock_delay_us;
}

static bool sample_mock_led(void *context, bool active)
{
    sample_mock_t *mock = context;
    if (!active) ++mock->led_inactive_calls;
    return mock->led_succeeds;
}

static void sample_mock_delay(void *context, uint32_t delay_us)
{
    sample_mock_t *mock = context;
    mock->now_us += delay_us;
}

static bool sample_mock_read_raw(void *context, int *raw)
{
    sample_mock_t *mock = context;
    mock->locked_during_read = mock->lock_calls > mock->unlock_calls;
    if (!mock->read_succeeds) return false;
    *raw = mock->raw;
    mock->now_us += 8U;
    return true;
}

static bool sample_mock_calibrate(void *context, int raw, int *millivolts)
{
    sample_mock_t *mock = context;
    assert(raw == mock->raw);
    mock->now_us += mock->calibration_delay_us;
    *millivolts = mock->millivolts;
    return true;
}

static uint64_t sample_mock_now(void *context)
{
    const sample_mock_t *mock = context;
    return mock->now_us;
}

static bool sample_mock_cancelled(void *context)
{
    const sample_mock_t *mock = context;
    return mock->cancelled;
}

static gp2y_sample_outcome_t run_mock_sample(sample_mock_t *mock,
        gp2y_sample_transaction_result_t *result)
{
    gp2y_sample_operations_t operations = {
        .adc_lock = sample_mock_lock,
        .adc_unlock = sample_mock_unlock,
        .set_led_active = sample_mock_led,
        .delay_us = sample_mock_delay,
        .read_adc_raw = sample_mock_read_raw,
        .calibrate_adc = sample_mock_calibrate,
        .now_us = sample_mock_now,
        .cancelled = sample_mock_cancelled,
        .context = mock,
    };
    gp2y_sample_timing_t timing = {
        .sample_offset_us = 280U,
        .led_pulse_us = 320U,
        .sample_delay_tolerance_us = 40U,
        .pulse_width_tolerance_us = 80U,
        .limits = {
            .caution_mv = 2200,
            .hard_stop_mv = 2400,
            .saturation_raw_min = 4063,
        },
    };
    return gp2y_run_sample_transaction(&operations, &timing, result);
}

typedef struct {
    gp2y_calibration_record_t slots[2];
    bool slot_valid[2];
    uint8_t active;
    bool fail_slot_readback;
    bool fail_selector_readback;
} calibration_store_mock_t;

static bool store_mock_read_slot(void *context, uint8_t slot,
                                 gp2y_calibration_record_t *record)
{
    calibration_store_mock_t *mock = context;
    if (slot > 1U || !mock->slot_valid[slot] ||
            (mock->fail_slot_readback && slot != mock->active)) return false;
    *record = mock->slots[slot];
    return true;
}

static bool store_mock_write_slot(void *context, uint8_t slot,
                                  const gp2y_calibration_record_t *record)
{
    calibration_store_mock_t *mock = context;
    if (slot > 1U || record == NULL) return false;
    mock->slots[slot] = *record;
    mock->slot_valid[slot] = true;
    return true;
}

static bool store_mock_read_active(void *context, uint8_t *slot)
{
    calibration_store_mock_t *mock = context;
    if (mock->fail_selector_readback) return false;
    *slot = mock->active;
    return true;
}

static bool store_mock_write_active(void *context, uint8_t slot)
{
    calibration_store_mock_t *mock = context;
    if (slot > 1U) return false;
    mock->active = slot;
    return true;
}

static bool store_mock_commit(void *context)
{
    return context != NULL;
}

static gp2y_calibration_store_ops_t store_mock_ops(
        calibration_store_mock_t *mock)
{
    gp2y_calibration_store_ops_t operations = {
        .read_slot = store_mock_read_slot,
        .write_slot = store_mock_write_slot,
        .read_active_slot = store_mock_read_active,
        .write_active_slot = store_mock_write_active,
        .commit = store_mock_commit,
        .context = mock,
    };
    return operations;
}

static void test_gp2y_command_parser_and_boot_state(void)
{
    assert(gp2y_direct_state_on_boot() == GP2Y_DIRECT_DISARMED);
    assert(gp2y_direct_state_after_precheck(GP2Y_ADC_ACCEPT) ==
            GP2Y_DIRECT_ARMED);
    assert(gp2y_direct_state_after_precheck(GP2Y_ADC_CAUTION) ==
            GP2Y_DIRECT_ARMED);
    assert(gp2y_direct_state_after_precheck(GP2Y_ADC_HARD_STOP) ==
            GP2Y_ADC_LIMIT);
    assert(gp2y_direct_state_after_precheck(GP2Y_ADC_SATURATION) ==
            GP2Y_ADC_SATURATED);
    assert(gp2y_direct_state_after_disarm() == GP2Y_DIRECT_DISARMED);
    /* A reboot always re-enters the same non-persistent disarmed policy. */
    assert(gp2y_direct_state_on_boot() == GP2Y_DIRECT_DISARMED);
    assert(strcmp(gp2y_direct_state_name(GP2Y_DIRECT_DISARMED),
            "DIRECT_DISARMED") == 0);
    assert(strcmp(gp2y_calibration_state_name(GP2Y_CAL_UNCALIBRATED),
            "UNCALIBRATED") == 0);
    assert(gp2y_command_parse("GP2Y STATUS", strlen("GP2Y STATUS")) ==
            GP2Y_COMMAND_STATUS);
    assert(gp2y_command_parse("GP2Y DIRECT ARM",
            strlen("GP2Y DIRECT ARM")) == GP2Y_COMMAND_DIRECT_ARM);
    assert(gp2y_command_parse("GP2Y DIRECT DISARM",
            strlen("GP2Y DIRECT DISARM")) == GP2Y_COMMAND_DIRECT_DISARM);
    assert(gp2y_command_parse("GP2Y CAL START", strlen("GP2Y CAL START")) ==
            GP2Y_COMMAND_CAL_START);
    assert(gp2y_command_parse("GP2Y CAL STATUS", strlen("GP2Y CAL STATUS")) ==
            GP2Y_COMMAND_CAL_STATUS);
    assert(gp2y_command_parse("GP2Y CAL COMMIT", strlen("GP2Y CAL COMMIT")) ==
            GP2Y_COMMAND_CAL_COMMIT);
    assert(gp2y_command_parse("GP2Y CAL ABORT", strlen("GP2Y CAL ABORT")) ==
            GP2Y_COMMAND_CAL_ABORT);
    assert(gp2y_command_parse("GP2Y ARM", strlen("GP2Y ARM")) ==
            GP2Y_COMMAND_UNKNOWN);

    gp2y_command_parser_t parser;
    gp2y_command_parser_init(&parser);
    const char *command = "GP2Y STATUS\r\n";
    gp2y_command_t parsed = GP2Y_COMMAND_NONE;
    for (size_t i = 0; command[i] != '\0'; ++i) {
        gp2y_command_t next = gp2y_command_parser_feed(&parser, command[i]);
        if (next != GP2Y_COMMAND_NONE) parsed = next;
    }
    assert(parsed == GP2Y_COMMAND_STATUS);
    char oversized[GP2Y_COMMAND_MAX_CHARS + 10U];
    memset(oversized, 'X', sizeof(oversized));
    for (size_t i = 0; i < sizeof(oversized); ++i) {
        assert(gp2y_command_parser_feed(&parser, oversized[i]) ==
                GP2Y_COMMAND_NONE);
    }
    assert(gp2y_command_parser_feed(&parser, '\n') ==
            GP2Y_COMMAND_OVERSIZED);
}

static void test_gp2y_truthful_ui_text(void)
{
    gp2y_ui_text_t text;
    gp2y_format_ui_text(GP2Y_DIRECT_ARMED, GP2Y_CAL_CALIBRATED,
            true, false, 1010, 110, 5, &text);
    assert(strcmp(text.value, "Vo:1010") == 0);
    assert(strcmp(text.meta, "dV:110") == 0);
    assert(strcmp(text.mode, "DIRECT CAL") == 0);
    gp2y_format_ui_text(GP2Y_DIRECT_ARMED, GP2Y_CAL_UNCALIBRATED,
            true, false, 900, 0, 7, &text);
    assert(strcmp(text.value, "Vo:900") == 0);
    assert(strcmp(text.meta, "UNCAL") == 0);
    assert(strcmp(text.mode, "UNCAL DIRECT") == 0);
    gp2y_format_ui_text(GP2Y_ADC_LIMIT, GP2Y_CAL_UNCALIBRATED,
            true, false, 2400, 0, 0, &text);
    assert(strcmp(text.meta, "ADC LIMIT") == 0);
    gp2y_format_ui_text(GP2Y_ADC_SATURATED, GP2Y_CAL_UNCALIBRATED,
            true, false, 2450, 0, 0, &text);
    assert(strcmp(text.meta, "ADC SAT") == 0);
    gp2y_format_ui_text(GP2Y_ADC_ERROR, GP2Y_CAL_UNCALIBRATED,
            false, false, 0, 0, 0, &text);
    assert(strcmp(text.meta, "ADC ERROR") == 0);
    gp2y_format_ui_text(GP2Y_DIRECT_ARMED, GP2Y_CAL_STALE,
            true, true, 900, 0, 1200, &text);
    assert(strcmp(text.value, "STALE") == 0);
    assert(strstr(text.value, "PM") == NULL);
    assert(strstr(text.meta, "AQI") == NULL);
}

static void test_gp2y_adc_policy_and_delta(void)
{
    gp2y_adc_limits_t limits = {
        .caution_mv = 2200,
        .hard_stop_mv = 2400,
        .saturation_raw_min = 4063,
    };
    assert(gp2y_evaluate_adc(100, 200, 150, 1000, &limits) ==
            GP2Y_ADC_ACCEPT);
    assert(gp2y_evaluate_adc(100, 3000, 2000, 2200, &limits) ==
            GP2Y_ADC_CAUTION);
    assert(gp2y_evaluate_adc(100, 3500, 2000, 2400, &limits) ==
            GP2Y_ADC_HARD_STOP);
    assert(gp2y_evaluate_adc(100, 4063, 2000, 2300, &limits) ==
            GP2Y_ADC_SATURATION);
    assert(gp2y_evaluate_adc(-1, 100, 50, 50, &limits) ==
            GP2Y_ADC_INVALID);
    assert(gp2y_delta_millivolts(1200, 900) == 300);
    assert(gp2y_delta_millivolts(800, 900) == 0);
}

static void test_gp2y_cleanup_and_adc_mutex_contract(void)
{
    gp2y_sample_transaction_result_t result;
    sample_mock_t success = {
        .lock_succeeds = true,
        .read_succeeds = true,
        .led_succeeds = true,
        .raw = 1000,
        .millivolts = 900,
        .calibration_delay_us = 250U,
        .unlock_delay_us = 250U,
    };
    assert(run_mock_sample(&success, &result) == GP2Y_SAMPLE_OK);
    assert(success.locked_during_read);
    assert(success.lock_calls == 1U && success.unlock_calls == 1U);
    assert(result.led_cleanup_attempted && result.led_inactive);
    assert(result.sample_delay_us == 280U);
    assert(result.pulse_width_us == 320U);

    sample_mock_t failures[] = {
        {.lock_succeeds = false, .read_succeeds = true, .led_succeeds = true},
        {.lock_succeeds = true, .read_succeeds = false, .led_succeeds = true},
        {.lock_succeeds = true, .read_succeeds = true, .led_succeeds = true,
         .cancelled = true},
        {.lock_succeeds = true, .read_succeeds = true, .led_succeeds = true,
         .raw = 4063, .millivolts = 2300},
        {.lock_succeeds = true, .read_succeeds = true, .led_succeeds = true,
         .raw = 3500, .millivolts = 2400},
    };
    for (size_t i = 0; i < sizeof(failures) / sizeof(failures[0]); ++i) {
        (void)run_mock_sample(&failures[i], &result);
        assert(result.led_cleanup_attempted);
        assert(result.led_inactive);
        assert(failures[i].led_inactive_calls >= 2U);
        assert(failures[i].unlock_calls <= failures[i].lock_calls);
    }
}

static void test_gp2y_calibration_and_store_transaction(void)
{
    gp2y_calibration_accumulator_t calibration;
    assert(gp2y_calibration_start(&calibration, UINT64_C(1000000)));
    bool finalized = false;
    for (uint64_t second = 0; second < GP2Y_CALIBRATION_SECONDS; ++second) {
        assert(gp2y_calibration_record_valid(&calibration,
                UINT64_C(1000000) + second * UINT64_C(1000000) + 100U,
                900 + (int)(second % 5U), &finalized));
    }
    assert(gp2y_calibration_tick(&calibration,
            UINT64_C(1000000) +
                    GP2Y_CALIBRATION_SECONDS * UINT64_C(1000000),
            &finalized));
    assert(calibration.completed);
    assert(gp2y_calibration_has_enough_data(&calibration));
    assert(calibration.summary.valid_seconds == GP2Y_CALIBRATION_SECONDS);
    assert(calibration.summary.candidate_voc_mv >= 900);
    assert(calibration.summary.candidate_voc_mv <= 904);
    gp2y_calibration_reset(&calibration);
    assert(!calibration.active && !calibration.completed);

    calibration_store_mock_t store = {0};
    gp2y_calibration_record_create(900, &store.slots[0]);
    store.slot_valid[0] = true;
    store.active = 0U;
    gp2y_calibration_store_ops_t operations = store_mock_ops(&store);
    int verified = 0;
    assert(gp2y_calibration_store_commit(&operations, 920, &verified));
    assert(verified == 920 && store.active == 1U);
    int loaded = 0;
    assert(gp2y_calibration_store_load(&operations, &loaded));
    assert(loaded == 920);

    calibration_store_mock_t failing = {0};
    gp2y_calibration_record_create(875, &failing.slots[0]);
    failing.slot_valid[0] = true;
    failing.active = 0U;
    failing.fail_slot_readback = true;
    operations = store_mock_ops(&failing);
    assert(!gp2y_calibration_store_commit(&operations, 930, &verified));
    assert(failing.active == 0U);
    failing.fail_slot_readback = false;
    assert(gp2y_calibration_store_load(&operations, &loaded));
    assert(loaded == 875);
}

static void test_invalid_adc_and_uncalibrated_mq7(void)
{
    int average = 0;
    const int invalid_samples[] = {1024, -1, 2048};
    assert(adc_samples_average(invalid_samples, 3, &average) ==
            SENSOR_STATUS_OUT_OF_RANGE);
    const int overflow_samples[] = {1024, 4096};
    assert(adc_samples_average(overflow_samples, 2, &average) ==
            SENSOR_STATUS_OUT_OF_RANGE);

    mq7_reading_t reading = {0};
    mq7_calibration_t missing = {0};
    assert(mq7_convert_adc(1200, &missing, &reading) ==
            SENSOR_STATUS_CALIBRATION_MISSING);
    assert(reading.adc_millivolts == 1200);
    assert(isnan(reading.co_ppm));
    /* A real zero-millivolt acquisition is still raw evidence. Without a
     * calibration record, conversion truthfully reports calibration_missing
     * rather than implying a calibrated CO range decision. */
    assert(mq7_convert_adc(0, &missing, &reading) ==
            SENSOR_STATUS_CALIBRATION_MISSING);
    assert(reading.adc_millivolts == 0);
    assert(isnan(reading.co_ppm));

    mq7_calibration_t present = {
        .valid = true,
        .sensor_supply_mv = 5000.0,
        .adc_divider_ratio = 2.0,
        .load_resistor_ohm = 10000.0,
        .clean_air_resistance_ohm = 10000.0,
        .curve_a = 100.0,
        .curve_b = -1.0,
    };
    assert(mq7_convert_adc(0, &present, &reading) ==
            SENSOR_STATUS_OUT_OF_RANGE);
}

static void test_gp2y_bounded_filter(void)
{
    const int raw[] = {100, 500, 200, 400, 300};
    const int millivolts[] = {10, 50, 20, 40, 30};
    gp2y_filter_result_t result;
    assert(gp2y_filter_samples(raw, millivolts, 5, &result));
    assert(result.sample_count == 5);
    assert(result.raw_first == 100);
    assert(result.raw_min == 100);
    assert(result.raw_max == 500);
    assert(result.raw_average == 300);
    assert(result.millivolts_average == 30);
    assert(!result.saturated);

    const int saturated_raw[] = {100, 4095, 200};
    const int saturated_mv[] = {80, 2450, 160};
    assert(gp2y_filter_samples(saturated_raw, saturated_mv, 3, &result));
    assert(result.saturated);
    const int invalid_raw[] = {100, -1, 200};
    assert(!gp2y_filter_samples(invalid_raw, saturated_mv, 3, &result));
}

static void test_mq7_heater_cycle(void)
{
    assert(mq7_cycle_phase(0) == MQ7_PHASE_HIGH_HEAT);
    assert(mq7_cycle_phase(MQ7_HIGH_HEAT_MS - 1) == MQ7_PHASE_HIGH_HEAT);
    assert(mq7_cycle_phase(MQ7_HIGH_HEAT_MS) == MQ7_PHASE_LOW_HEAT);
    assert(mq7_cycle_phase(MQ7_HIGH_HEAT_MS + MQ7_LOW_HEAT_MS -
            MQ7_SAMPLE_WINDOW_MS) == MQ7_PHASE_SAMPLE);
    assert(mq7_cycle_phase(MQ7_HIGH_HEAT_MS + MQ7_LOW_HEAT_MS) ==
            MQ7_PHASE_HIGH_HEAT);
}

static void test_bme680_invalid_status(void)
{
    sensor_status_t gas_status;
    assert(bme680_validate_frame_status(BME68X_W_NO_NEW_DATA, 0, 0,
            &gas_status) == SENSOR_STATUS_NO_NEW_DATA);
    assert(gas_status == SENSOR_STATUS_NO_NEW_DATA);
    assert(bme680_validate_frame_status(BME68X_OK, 1,
            BME68X_NEW_DATA_MSK, &gas_status) == SENSOR_STATUS_VALID);
    assert(gas_status == SENSOR_STATUS_NO_NEW_DATA);
    assert(bme680_validate_frame_status(BME68X_OK, 1,
            BME68X_NEW_DATA_MSK | BME68X_GASM_VALID_MSK,
            &gas_status) == SENSOR_STATUS_VALID);
    assert(gas_status == SENSOR_STATUS_HEATER_WARMUP);
    assert(bme680_validate_frame_status(-3, 1,
            BME68X_NEW_DATA_MSK, &gas_status) == SENSOR_STATUS_IO_ERROR);
}

static void test_bounded_provisioning_parser(void)
{
    static const uint8_t valid[] =
            "HomeWiFi\0" "password8\0" "192.168.1.2\0"
            "env-01\0" "living-room\0"
            "0123456789abcdef0123456789abcdef\0";
    app_config_t configuration;
    assert(provisioning_parse_config(valid, sizeof(valid) - 1, &configuration));
    assert(strcmp(configuration.node_id, "env-01") == 0);
    assert(strcmp(configuration.room_id, "living-room") == 0);
    assert(strcmp(configuration.auth_key,
            "0123456789abcdef0123456789abcdef") == 0);

    assert(!provisioning_parse_config(valid, sizeof(valid) - 2, &configuration));
    uint8_t trailing[sizeof(valid)];
    memcpy(trailing, valid, sizeof(valid) - 1);
    trailing[sizeof(valid) - 1] = 'x';
    assert(!provisioning_parse_config(trailing, sizeof(trailing), &configuration));

    uint8_t control[] =
            "Bad\x01SSID\0" "password8\0" "192.168.1.2\0"
            "env-01\0" "room\0";
    assert(!provisioning_parse_config(control, sizeof(control) - 1, &configuration));
    uint8_t invalid_utf8[] = {
        0xC0, 0xAF, 0, 'p','a','s','s','w','o','r','d','8',0,
        '1','9','2','.','1','6','8','.','1','.','2',0,
        'e','n','v',0,'r','o','o','m',0
    };
    assert(!provisioning_parse_config(invalid_utf8,
            sizeof(invalid_utf8), &configuration));

    uint8_t oversized[96];
    memset(oversized, 'A', sizeof(oversized));
    size_t offset = 33;
    oversized[offset++] = 0;
    const char suffix[] = "password8\0" "192.168.1.2\0" "env\0" "room\0";
    memcpy(oversized + offset, suffix, sizeof(suffix) - 1);
    offset += sizeof(suffix) - 1;
    assert(!provisioning_parse_config(oversized, offset, &configuration));
}

static void test_invalid_metrics_are_not_numbers(void)
{
    environment_raw_sensor_sample_t sample = {
        .bme680_status = SENSOR_STATUS_NO_NEW_DATA,
        .bme680_gas_status = SENSOR_STATUS_HEATER_WARMUP,
        .bme680_temperature_degc = 25.1,
        .bme680_humidity_percent = 55.4,
        .pressure_hpa = 1013.25,
        .gas_resistance_ohm = 150000.0,
        .mq7_status = SENSOR_STATUS_CALIBRATION_MISSING,
        .mq7_phase = MQ7_PHASE_SAMPLE,
        .mq7_co_ppm = 1.8,
        .mq7_adc_millivolts = 1200,
        .gp2y1010_status = SENSOR_STATUS_SAFETY_BLOCKED,
        .sequence = 42,
        .observed_at_uptime_ms = 123456,
    };
    char json[3072];
    assert(environment_sensor_pipeline_build_reading(
            "env-01", "living-room", &sample,
            json, sizeof(json)));
    assert(strstr(json, "\"schemaVersion\":1") != NULL);
    assert(strstr(json, "\"observedAtEpochMs\":null") != NULL);
    assert(strstr(json, "\"observedAtUptimeMs\":123456") != NULL);
    assert(strstr(json,
            "\"ambientTemperature\":{\"status\":\"no_new_data\",\"value\"") == NULL);
    assert(strstr(json,
            "\"co\":{\"status\":\"calibration_missing\",\"value\"") == NULL);
    assert(strstr(json,
            "\"dustRawAdc\":") == NULL);
    assert(strstr(json, "pm25") == NULL);
    assert(strstr(json,
            "\"coRawAdcMillivolts\":{\"status\":\"raw_uncalibrated\",\"value\":1200.000") != NULL);
    assert(strstr(json,
            "\"eco2\":{\"status\":\"unsupported\"") != NULL);
    assert(strstr(json, "\"dht22\":\"unsupported\"") != NULL);
    assert(strstr(json,
            "\"fusionStatus\":\"unsupported_dht22_removed\"") != NULL);
}

static void test_bme680_is_the_real_ambient_source(void)
{
    environment_raw_sensor_sample_t sample = {
        .bme680_status = SENSOR_STATUS_VALID,
        .bme680_gas_status = SENSOR_STATUS_VALID,
        .bme680_temperature_degc = 31.75,
        .bme680_humidity_percent = 69.25,
        .pressure_hpa = 1009.8,
        .gas_resistance_ohm = 1430000.0,
        .mq7_status = SENSOR_STATUS_CALIBRATION_MISSING,
        .mq7_phase = MQ7_PHASE_LOW_HEAT,
        .mq7_co_ppm = NAN,
        .mq7_adc_millivolts = 524,
        .gp2y1010_status = SENSOR_STATUS_SAFETY_BLOCKED,
        .sequence = 43,
        .observed_at_epoch_ms = 1720962000000ULL,
        .observed_at_uptime_ms = 128456,
    };
    char json[3072];
    assert(environment_sensor_pipeline_build_reading(
            "env-01", "living-room", &sample, json, sizeof(json)));
    assert(strstr(json,
            "\"ambientTemperature\":{\"status\":\"valid\",\"value\":31.750,"
            "\"unit\":\"degC\",\"source\":\"BME680\"}") != NULL);
    assert(strstr(json,
            "\"relativeHumidity\":{\"status\":\"valid\",\"value\":69.250,"
            "\"unit\":\"percent_rh\",\"source\":\"BME680\"}") != NULL);
    assert(strstr(json, "\"dht22\":\"unsupported\"") != NULL);
    assert(strstr(json, "\"source\":\"DHT22\"") == NULL);
}

static void test_gp2y_raw_telemetry_is_uncalibrated(void)
{
    environment_raw_sensor_sample_t sample = {
        .bme680_status = SENSOR_STATUS_NO_NEW_DATA,
        .bme680_gas_status = SENSOR_STATUS_NO_NEW_DATA,
        .mq7_status = SENSOR_STATUS_NOT_INITIALIZED,
        .gp2y1010_status = SENSOR_STATUS_RAW_UNCALIBRATED,
        .gp2y1010_sample_count = 8,
        .gp2y1010_raw_first = 0,
        .gp2y1010_raw_min = 0,
        .gp2y1010_raw_max = 0,
        .gp2y1010_raw_average = 0,
        .gp2y1010_vo_millivolts = 0,
        .gp2y1010_direct_state = GP2Y_DIRECT_ARMED,
        .gp2y1010_calibration_state = GP2Y_CAL_UNCALIBRATED,
        .gp2y1010_direct_bench_mode = true,
        .gp2y1010_last_success_us = 5000,
        .sequence = 44,
        .observed_at_uptime_ms = 130000,
    };
    char json[3072];
    assert(environment_sensor_pipeline_build_reading(
            "env-01", "living-room", &sample, json, sizeof(json)));
    assert(strstr(json,
            "\"dustRawAdc\":{\"status\":\"raw_uncalibrated\",\"value\":0.000") != NULL);
    assert(strstr(json,
            "\"dustVoMillivolts\":{\"status\":\"raw_uncalibrated\",\"value\":0.000") != NULL);
    assert(strstr(json, "\"dustCalibrationState\":\"UNCALIBRATED\"") != NULL);
    assert(strstr(json, "\"dustElectricalMode\":\"DIRECT_BENCH\"") != NULL);
    assert(strstr(json, "\"gp2y1010au0f\":\"raw_uncalibrated\"") != NULL);
    assert(strstr(json, "pm25") == NULL);
    assert(strstr(json, "PM2.5") == NULL);
    assert(strstr(json, "PM10") == NULL);
    assert(strstr(json, "mg/m3") == NULL);
    assert(strstr(json, "AQI") == NULL);
}

static void test_gp2y_capability_is_raw_only(void)
{
    const char *descriptor = environment_capability_descriptor_json();
    assert(descriptor != NULL);
    assert(strstr(descriptor, "\"dustRawAdc\"") != NULL);
    assert(strstr(descriptor, "\"dustVoMillivolts\"") != NULL);
    assert(strstr(descriptor, "\"dustVocMillivolts\"") != NULL);
    assert(strstr(descriptor, "\"dustDeltaMillivolts\"") != NULL);
    assert(strstr(descriptor, "GP2Y1010AU0F_ADC_RAW") != NULL);
    assert(strstr(descriptor, "GP2Y1014") == NULL);
    assert(strstr(descriptor, "pm25") == NULL);
    assert(strstr(descriptor, "mg/m3") == NULL);
    assert(strstr(descriptor, "AQI") == NULL);
    assert(strcmp(sensor_status_name(SENSOR_STATUS_SATURATED),
            "saturated") == 0);
    assert(strcmp(sensor_status_name(SENSOR_STATUS_SAFETY_BLOCKED),
            "safety_blocked") == 0);
}

int main(void)
{
    test_gp2y_command_parser_and_boot_state();
    test_gp2y_truthful_ui_text();
    test_gp2y_adc_policy_and_delta();
    test_gp2y_cleanup_and_adc_mutex_contract();
    test_gp2y_calibration_and_store_transaction();
    test_invalid_adc_and_uncalibrated_mq7();
    test_gp2y_bounded_filter();
    test_mq7_heater_cycle();
    test_bme680_invalid_status();
    test_bounded_provisioning_parser();
    test_invalid_metrics_are_not_numbers();
    test_bme680_is_the_real_ambient_source();
    test_gp2y_raw_telemetry_is_uncalibrated();
    test_gp2y_capability_is_raw_only();
    puts("environment_safety_tests: all tests passed");
    return 0;
}
