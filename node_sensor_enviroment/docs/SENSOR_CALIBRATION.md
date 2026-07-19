# Sensor calibration and wiring contract

The firmware has no fallback calibration constants. Missing or malformed values keep the affected
metric invalid; the telemetry envelope reports `calibration_missing` and may include the calibrated
ESP32 ADC voltage as `raw_uncalibrated`.

Current installed wiring is MQ7 AO on GPIO2/ADC1_CH1, GP2Y1010AU0F active-low
LED control on GPIO4 and Vo on GPIO5/ADC1_CH4, and BME680 I2C on GPIO8/GPIO9.
DHT22 is permanently removed. ADC1 has exactly one firmware manager and mutex;
GPIO2 and GPIO5 are separate channels on that shared unit.

## NVS namespace `sensor_cal`

All integer values are unsigned unless noted.

| Key | Type | Scale and meaning |
|---|---|---|
| `mq7_r0_mohm` | `u32` | Calibrated MQ7 clean-air resistance R0 in milliohms. |
| `mq7_rl_mohm` | `u32` | Board load resistance RL in milliohms. |
| `mq7_vc_mv` | `u32` | MQ7 sensing-circuit supply in millivolts. |
| `mq7_div_ppm` | `u32` | Ratio from ADC-pin voltage to sensor output voltage, multiplied by 1,000,000. |
| `mq7_a_milli` | `u32` | Board/calibration curve coefficient A, multiplied by 1,000. |
| `mq7_b_milli` | `i32` | Negative curve exponent B, multiplied by 1,000. |
Every MQ7 key must be present and valid before its engineering-unit metric is emitted.
Calibration values must come from the assembled board and its actual ADC divider, not a generic
example curve.

## MQ7 module and raw acquisition

The installed three-pin module exposes only VCC, GND, and AO. AO is wired to GPIO2/ADC1_CH1. There
is no MCU heater-control input, so firmware must not initialize PWM/LEDC or gate ADC acquisition on
software heater-phase metadata. Every diagnostic cycle logs raw sample range/average and calibrated
ESP32-pin millivolts. CO ppm remains invalid until the assembled module and any ADC divider have
real NVS calibration values. Verify AO never exceeds the ESP32-S3 ADC electrical limit.

## GP2Y1010AU0F direct clean-air bench mode

The bare sensor is powered from 5 V. Its 150-ohm resistor and 220-uF capacitor
belong to the LED circuit and do not limit Vo. Installed ESP-IDF 5.3.2 source
(`components/hal/esp32s3/include/hal/adc_ll.h`) documents a recommended
calibrated 12 dB range of 150..2450 mV and notes that nominal full scale is
limited by VDD_A. The installed package does not contain the chip datasheet's
absolute-maximum pin table. ADC attenuation therefore cannot be treated as
over-voltage protection.

`BOARD_GP2Y1010_ADC_SAFETY_VERIFIED` remains `0`.
`BOARD_GP2Y1010_DIRECT_BENCH_MODE` is a distinct user-authorized option and is
not safety verification. Every boot drives GPIO4 HIGH before NVS, ADC or sensor
initialization, leaves GPIO5 unconfigured, enters `DIRECT_DISARMED`, and
requires a fresh `GP2Y DIRECT ARM` command.

Arm acquires the shared ADC1 mutex with a bounded timeout, registers ADC1_CH4,
and takes eight LED-inactive preliminary samples. It reports raw min/max/mean
and calibrated millivolts. Continuous sampling is refused at the raw
saturation margin or at/above the 2400 mV software hard stop; 2200 mV is a
caution. These thresholds do not protect the pin electrically.

While armed, each acquisition takes the ADC1 mutex, drives GPIO4 LOW, waits
about 280 us with the ESP microsecond delay API, samples Vo, restores GPIO4
HIGH around 320 us, releases the mutex, and yields for the remainder of the
roughly 10 ms cycle. Saturation, hard stop, ADC error, lock timeout, timing
failure, cancellation and disarm all converge on the same LED-HIGH cleanup and
stop automatic retries.

After at least 60 seconds of boot stabilization, `GP2Y CAL START` records up
to 600 fixed one-second aggregates over 10 minutes. Candidate Voc is the
median of the valid one-second medians. `GP2Y CAL COMMIT` is explicit and is
refused unless data, fault, reset, watchdog and BME680/MQ7/display progress
guards pass and candidate Voc is within the measured range and at most the
Sharp clean-air maximum of 1500 mV.

## NVS namespace `gp2y_cal`

Voc uses two checksummed record slots plus an active-slot selector. Commit is
write, `nvs_commit`, readback and byte verification before the selector is
advanced. A failed readback leaves the previous valid slot available. The
firmware never erases unrelated NVS to recover from an initialization error.

Public dust output contains only `dustRawAdc`, `dustVoMillivolts`,
`dustVocMillivolts`, `dustDeltaMillivolts`, calibration state,
`DIRECT_BENCH`, sample age, and saturation/error state. No particulate
concentration, AQI, or air-quality category is calculated.
