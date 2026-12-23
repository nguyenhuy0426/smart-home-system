# GP2Y1010AU0F direct-bench integration report

Date: 2026-07-17T04:27:02+07:00  
Project: `/home/huynn/smart_home/node_sensor_enviroment`  
Required ESP32-S3 port: `/dev/ttyACM0`  
Required stable identity: `/dev/serial/by-id/usb-Espressif_USB_JTAG_serial_debug_unit_3C:0F:02:D3:F2:4C-if00`  
Final status: **SOURCE, HOST TEST AND BUILD VERIFIED; UPLOAD/CALIBRATION BLOCKED BY PORT IDENTITY MISMATCH**

## Outcome

The firmware implements the user-authorized clean-air direct bench workflow while keeping `BOARD_GP2Y1010_ADC_SAFETY_VERIFIED=0` and the separate `BOARD_GP2Y1010_DIRECT_BENCH_MODE=1`. Direct bench mode is not reported as electrical safety verification.

Every boot sets the active-low GP2Y LED GPIO4 HIGH before logging, NVS, ADC, or other sensor initialization. GPIO5 is not registered or sampled at boot, armed state is never loaded from NVS, and sampling requires `GP2Y DIRECT ARM` after every restart. BME680, MQ7, BLE/local-first behavior, and the DARK/LIGHT display path remain independent of the disarmed dust channel.

The source is ready for the required physical workflow, but no upload was attempted. The required stable Espressif by-id path is absent, and the current `/dev/ttyACM0` identifies as `1a86_USB_Single_Serial_<ENV_USB_SERIAL>` (vendor `1a86`, product `55d3`), not the expected Espressif USB JTAG serial debug unit. Uploading would risk flashing the wrong device.

## Implemented behavior

- Exact fixed-size streaming parser for:
  - `GP2Y STATUS`
  - `GP2Y DIRECT ARM`
  - `GP2Y DIRECT DISARM`
  - `GP2Y CAL START`
  - `GP2Y CAL STATUS`
  - `GP2Y CAL COMMIT`
  - `GP2Y CAL ABORT`
- Safe rejection and line discard for oversized or unknown commands, with no heap allocation per command.
- Required state strings: `DIRECT_DISARMED`, `DIRECT_ARMED`, `ADC_LIMIT`, `ADC_SATURATED`, `ADC_ERROR`, `CALIBRATING`, `UNCALIBRATED`, `CALIBRATED`, and `STALE`.
- Manual arm precheck under the shared ADC1 mutex with eight bounded LED-inactive ADC samples and raw min/max/average plus calibrated-mV logging.
- Configured software thresholds: caution 2200 mV, hard stop 2400 mV, and raw saturation at 32 counts below 12-bit full scale. They are explicitly software stops, not electrical protection.
- Production sample transaction uses one cleanup path: ADC1 lock, GPIO4 LOW, microsecond delay to about 280 us, ADC read, GPIO4 HIGH at about 320 us, mutex release, and a FreeRTOS yield for the remainder of the roughly 10 ms cycle.
- Cancellation, disarm, GPIO error, ADC error, lock timeout, timing error, saturation, hard stop, and shutdown all attempt GPIO4 HIGH cleanup. Saturation/hard stop/ADC/lock/timing faults latch a stopped state with no automatic retry.
- Bounded eight-value trimmed filter and raw, Vo, min/max/filter, sample/error/saturation, lock wait/timeout, software timing, last-success, age, task/core/priority/stack, heap, display, sensor-cycle, command and arm/disarm diagnostics.
- Fixed 600-second calibration accumulator with at most 128 values per second and at most 600 one-second aggregates. Candidate Voc is the median of valid one-second medians.
- Completion statistics include valid/invalid samples and seconds, min/max, mean, median, P05/P10/P90/P95, standard deviation, MAD, first/last-minute medians, drift, faults, ADC contention, subsystem progress, reset/watchdog/panic/brownout counters, and candidate Voc.
- Commit is explicit. It requires completed/enough data, no ADC/saturation/hard-stop/timing/lock/reset fault, advancing BME680/MQ7/display/telemetry counters, candidate inside the measured range, candidate at most Sharp's 1500 mV clean-air maximum, and working NVS.
- Dedicated `gp2y_cal` namespace with two checksummed record slots. Commit performs write, `nvs_commit`, readback, byte verification, selector update, commit, and final readback. A failed verification leaves the previous valid slot available. Unrelated NVS is not erased on initialization failure.
- Dust telemetry is limited to raw ADC, Vo, committed Voc, non-negative `Vo - Voc`, calibration/direct-bench state, sample age, and saturation/error state. No PM2.5, PM10, mass concentration, AQI, or air-quality category is produced.
- ST7789 dust strings are produced by host-tested code and cover `Vo:<mV>`, `dV:<mV>`, `UNCAL DIRECT`, `DIRECT CAL`, `ADC LIMIT`, `ADC SAT`, `ADC ERROR`, and `STALE`, while preserving DARK/LIGHT and BME680/MQ7 content.
- The sensor task subscribes to the installed ESP-IDF 5.3.2 task watchdog. It feeds only after bounded MQ7/GP2Y/BME680/display/telemetry progress, an explicit GP2Y pause, GPIO4 inactive verification, and shared-ADC acquisition/release.

## Final pin and configuration map

- GP2Y1010AU0F LED: GPIO4, active-low.
- GP2Y1010AU0F Vo: direct GPIO5 / ADC1_CH4 clean-air bench connection.
- MQ7 AO: GPIO2 / ADC1_CH1.
- BME680: SDA GPIO8, SCL GPIO9.
- ST7789: MOSI GPIO11, SCLK GPIO12, DC GPIO13, RST GPIO14, BL GPIO15, no CS.
- DHT22: permanently removed.
- ADC attenuation: installed ESP-IDF 5.3.2 `ADC_ATTEN_DB_12` with curve-fitting calibration.
- Console: primary ESP32-S3 USB Serial/JTAG at 115200 baud.
- Application partition and generated flash mapping: `0x20000`.

## Verification

### Source/static verified

- Installed ESP-IDF 5.3.2 GPIO, ADC oneshot, curve-fitting calibration, FreeRTOS mutex/task, NVS, reset-reason, heap and task-watchdog declarations were inspected before implementation.
- Generated `.pio/build/esp32-s3-devkitc-1/flasher_args.json` maps the application only to `0x20000`.
- Source/config/test search contains no particulate output key or calculation; the only forbidden terms are negative assertions in host tests.
- GP2Y production sample and calibration modules contain no `malloc`, `calloc`, `realloc`, or `free` call.
- `git diff --check` passes.

### Host-test verified

Commands:

```sh
rm -rf /tmp/environment-node-tests
cmake -S test -B /tmp/environment-node-tests
cmake --build /tmp/environment-node-tests --clean-first
ctest --test-dir /tmp/environment-node-tests --output-on-failure
```

Result: **1/1 passed** with `-Wall -Wextra -Werror -pedantic`.

Coverage includes disarmed/reboot policy, arm/disarm transitions, caution/hard-stop/saturation classification, cleanup on all injected sample failures, shared-lock transaction semantics, exact/oversized/unknown commands, 600-second calibration statistics, abort/commit store behavior, failed readback preserving old Voc, non-negative delta, truthful UI strings, particulate-output omission, and bounded fixed storage.

### ESP-IDF/PlatformIO build verified

Command:

```sh
~/.platformio/penv/bin/pio run -e esp32-s3-devkitc-1
```

Result: **SUCCESS**, PlatformIO espressif32 53.3.11 / ESP-IDF 5.3.2.

- RAM: 79,616 / 327,680 bytes (24.3%).
- Application flash: 1,744,084 / 2,097,152 bytes (83.2%).
- `firmware.bin`: 1,744,464 bytes, SHA-256 `f1b5844061bee23a8aea3dc9d8186cf55e33107258285d966d102053eb72cafe`.
- `firmware.elf`: 15,816,740 bytes, SHA-256 `322dc551b724a09a1016a27aafce7c7a0fa7b064b854be966cd0af52f74f8149`.

### Physical verification blocked

Read-only device evidence immediately before the intended upload:

- Required stable by-id path: absent.
- Current `/dev/ttyACM0`: character device, but udev identity is `1a86_USB_Single_Serial_<ENV_USB_SERIAL>`, not Espressif.
- Current `/dev/ttyACM0` owner check: no process reported by `fuser`.
- Upload: not attempted.
- Serial monitor: not opened.
- GP2Y arm/precheck/samples: not executed.
- Ten-minute calibration, commit, reboot validation, and ten-minute soak: not executed.
- The Arduino supply serial device was not opened, monitored, reset, uploaded to, or otherwise queried.

## Verification boundary

- Source/static: **verified**.
- Host tests: **verified**.
- ESP-IDF build/artifacts: **verified**.
- Physical serial runtime: **unverified, identity gate failed**.
- Clean-air Voc calibrated: **no**.
- Watchdog runtime: **unverified**.
- UI render code: **host/build verified**.
- UI pixels visually confirmed by user: **no**.
- Electrical production safety: **unverified**.
- Oscilloscope timing: **unverified**.
- Exact physical pulse timing: **not claimed**.
- Particulate concentration calibration: **not implemented and not claimed**.

## Files changed by this direct-bench continuation

- Configuration/docs: `config/capability_descriptor.env.jsonc`, `docs/README.md`, `docs/SENSOR_CALIBRATION.md`, `sdkconfig`, `sdkconfig.defaults`, `sdkconfig.esp32-s3-devkitc-1`.
- Headers: `include/adc_reader.h`, `include/board_pins.h`, `include/environment_sensor_pipeline.h`, `include/gp2y1010au0f.h`, `include/gp2y_bench.h`, `include/gp2y_calibration_store.h`, `include/nvs_config.h`, `include/sensor_status.h`.
- Sources: `src/CMakeLists.txt`, `src/adc_reader.c`, `src/display_st7789.c`, `src/environment_capability_descriptor.c`, `src/environment_sensor_pipeline.c`, `src/gp2y1010au0f.c`, `src/gp2y_bench.c`, `src/gp2y_calibration_store.c`, `src/main.c`, `src/nvs_config.c`, `src/sensor_status.c`.
- Tests/reports: `test/CMakeLists.txt`, `test/README.md`, `test/test_environment_safety.c`, `watch_dog/RUNTIME_DEBUG_REPORT.md`, both copies of this report.

Pre-existing target-tree changes, including the GP2Y1014 removal, GP2Y sample filter, MQ7 work, and sibling-project changes were preserved. No sibling project was modified by this continuation.

## Required continuation

Reconnect/expose the exact Espressif USB JTAG serial debug unit so the required stable by-id path resolves exactly to `/dev/ttyACM0`. Then rerun the identity, ownership, offset, host-test, build and diff gates; upload only to `/dev/ttyACM0`; capture the complete boot; verify `DIRECT_DISARMED`, GPIO4 inactive and BME680/MQ7/BLE/display continuity; execute the GP2Y commands; complete the full ten-minute calibration and guarded commit; reboot and verify disarmed plus loaded Voc; then perform the additional ten-minute soak.
