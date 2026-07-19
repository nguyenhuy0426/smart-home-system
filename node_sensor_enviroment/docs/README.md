<!-- Responsibility: documents the current environment-node firmware and physical wiring contract. -->

# Environment Sensor Node

Native ESP-IDF/PlatformIO firmware for an ESP32-S3 DevKitC-1. Local sensor acquisition and the
ST7789 display run without provisioning, Wi-Fi, a gateway, or cloud connectivity. BLE Mesh is used
only for unprovisioned setup; provisioned boots use Wi-Fi.

Installed wiring:

- MQ7 AO: GPIO2 / ADC1_CH1; raw mV is always sampled, ppm requires real calibration.
- BME680: SDA GPIO8, SCL GPIO9.
- ST7789: MOSI GPIO11, SCLK GPIO12, DC GPIO13, RST GPIO14, BLK GPIO15, no CS.
- GP2Y1010AU0F: active-low LED control GPIO4; Vo is physically connected to
  GPIO5 / ADC1_CH4 for the user-authorized clean-air bench only. Production
  safety verification remains `0`; direct bench mode starts disarmed on every
  boot and samples only after `GP2Y DIRECT ARM` passes its ADC precheck.
- DHT22: permanently removed; there is no DHT runtime path.

The ST7789 shows BME680, MQ7, the truthful DUST raw/safety state, and BLE/local
state. It never labels the dust channel as a concentration. Wall-clock
display uses the existing SNTP-synchronized system clock only after it passes
the validity check. Before synchronization it shows `--:--:--` and
`DATE UNSYNCED`. The firmware has no configured timezone source: synchronized
time is therefore labeled UTC, and DAY/NIGHT is withheld. If a real runtime
`TZ` configuration is supplied later, local time is used and the sun/moon
period icon is enabled; no timezone offset is hardcoded.

Schema-v1 telemetry keeps only `sensorStatus.dht22="unsupported"` for backward
compatibility. It emits no DHT22 value; the stable ambient temperature and
humidity metric keys now carry real BME680 values with source `BME680`.
Direct-bench telemetry is limited to raw ADC, Vo, committed clean-air Voc,
non-negative `Vo - Voc`, calibration/electrical mode, age and explicit
ADC fault state. It never emits particulate mass, AQI or a dust category.

The maintenance console is the ESP32-S3 USB Serial/JTAG port at 115200 baud.
Accepted fixed commands are `GP2Y STATUS`, `GP2Y DIRECT ARM`,
`GP2Y DIRECT DISARM`, `GP2Y CAL START`, `GP2Y CAL STATUS`,
`GP2Y CAL COMMIT`, and `GP2Y CAL ABORT`. Armed state is never persisted.

See `SENSOR_CALIBRATION.md` and `../watch_dog/RUNTIME_DEBUG_REPORT.md` for the calibration contract
and timestamped hardware evidence.
