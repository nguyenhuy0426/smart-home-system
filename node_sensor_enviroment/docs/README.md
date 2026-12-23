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

## Pairing / QR contract

The BOOT button (GPIO0) held for 5 s opens a 120 s QR pairing window. The ST7789 is the
only channel that carries the Static OOB to the operator, so `pairing_fsm_start()` fails
closed: if `display_st7789_show_qr()` returns false the FSM aborts **before** enabling the
provisioning beacon, zeroizes the OOB, and returns to `PAIRING_STATE_IDLE`. A beacon
advertising a secret nobody can read is never started. `qr_text` is never logged — only the
outcome. Regression coverage lives in `test/test_pairing_flow.c`
(`test_start_aborts_when_the_qr_cannot_be_rendered`).

## Bench status (last verified on hardware: 2026-08-26)

- **BME680** detected at I²C `0x77`, `chip_id=0x61`. Temperature, humidity and gas
  resistance are valid. **Pressure is gated to `nan`**: this module reports a stable
  ≈1754 hPa, outside the 300–1100 hPa operating range in BST-BME680-DS001, so
  `bme680_i2c.c` rejects it rather than publishing an impossible value.
- **MQ-7** raw ADC healthy (≈470 counts / ≈414 mV on ADC1_CH1) but
  `calibration_missing`, so `CO=nanppm` until the calibration run is performed.
- **GP2Y1014AU0F** stays `direct_disarmed` / `safety_verified=0` by design.
- **ST7789** renders the pairing QR; `PAIRING_FSM: Pairing started for NODE-ENV-01 (120s window)`.
- **BLE Mesh pairing discovery** works only with `CONFIG_BLE_MESH_PB_GATT=y`. Until
  2026-08-26 both nodes shipped with PB-GATT off, so they advertised nothing but the
  PB-ADV Unprovisioned Device Beacon (AD type `0x2B`), which carries no service UUID —
  the AOSP gateway's PB-GATT-only provisioner could never match it, and the 120 s
  pairing window always expired unseen. The node now advertises the Mesh Provisioning
  Service `0x1827` with its real 16-byte device UUID in the service data, and the
  gateway logs `Found BLE node: NODE-ENV-01 [3C:0F:02:xx:xx:xx]`. A `#error` guard in
  `src/ble_mesh_handler.c` fails the build if PB-GATT is ever turned back off, because
  `esp_ble_mesh_node_prov_enable()` silently masks unsupported bearers and still
  returns `ESP_OK`.
- Board identity: USB serial `usb-1a86_USB_Single_Serial_<ENV_USB_SERIAL>`. The ST7789 is
  SPI with no read-back and prints `ready` even with no panel attached — always confirm
  the board by the BME680 I²C probe line, never by the display line.
