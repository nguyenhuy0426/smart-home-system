# 🏠 Smart Home System & Edge AI Gateway (AOSP Android 15 + ESP32 BLE Mesh)

[![Platform](https://img.shields.io/badge/Platform-Android%2015%20AOSP%20%7C%20Raspberry%20Pi%204-green.svg)](https://source.android.com/)
[![Firmware](https://img.shields.io/badge/Firmware-ESP--IDF%20%7C%20ESP32--S3-blue.svg)](https://docs.espressif.com/projects/esp-idf/)
[![Edge AI](https://img.shields.io/badge/Edge%20AI-ONNX%20Runtime%20%7C%20YuNet%20%2B%20MobileFaceNet-orange.svg)](https://onnxruntime.ai/)
[![UI Framework](https://img.shields.io/badge/UI-Jetpack%20Compose%20Tablet%20Dashboard-purple.svg)](https://developer.android.com/jetpack/compose)
[![License](https://img.shields.io/badge/License-Apache%202.0-lightgrey.svg)](LICENSE)

An enterprise-grade, privacy-first Smart Home Ecosystem featuring an **Android 15 AOSP Edge Gateway** running on **Raspberry Pi 4 Model B** and a fleet of **ESP32-S3 BLE Mesh peripheral nodes** (Environment Sensing, Multi-Factor Access Control, and RTSP Video Streaming) with real-time Firebase cloud synchronization.

---

## 🌟 Key System Capabilities

- **🎯 Edge AI Face Recognition & Liveness Defense (Zero-Cloud Latency):**
  - High-speed face detection using **YuNet ONNX** with 5-point landmark alignment and real-time bounding box tracking.
  - 512-D facial feature embedding extraction via **MobileFaceNet / ArcFace ONNX**.
  - Presentation Attack Detection (PAD) anti-spoofing via **MiniFASNet ONNX**.
  - Hardware-accelerated local encrypted SQLite Keystore storage.
- **🛡️ Multi-Factor Hardware Access Control Node (`node_rfid_finger_print`):**
  - **ESP32-S3** controlling **MFRC522 RFID** (13.56MHz SPI), **TZM1026 Optical Fingerprint** (UART), **MPR121 Capacitive Touch Keypad** (I2C), **SSD1306 OLED**, and **Relay Door Strike**.
  - Authenticated Gateway Face Unlock via **ECDSA P-256 signed assertions** transmitted over BLE Mesh Vendor Model.
- **🌱 Environmental Multi-Sensor Node (`node_sensor_enviroment`):**
  - **BME680 / DHT22** (Temperature & Humidity & Atmospheric Pressure), **MQ-7** (Carbon Monoxide), **GP2Y1014AU0F** (Dust PM2.5), displayed in real-time on **ST7789 IPS LCD**.
- **📹 CSI / RTSP Camera Subsystem & Auto-Recovery Watchdog:**
  - Raspberry Pi 4 Camera CSI driver (`libcamera` HAL) integration with **Auto-Recovery Watchdog** (`CameraAccessController.kt`) recovering from V4L2 queue drops.
  - Dynamic **Camera Power Toggle** switch with minimalist standby view.
  - Configurable external IP Camera **RTSP video decoding** and NAT Port Forwarding.
- **✨ High-End Minimalist Liquid Luxe Tablet UI (Jetpack Compose, 1920x1080):**
  - **Collapsible Navigation Rail** (`72dp` <-> `220dp`) with smooth spring physics.
  - Custom Canvas-drawn vector iconography (Phosphor / Sharp stroke, zero emojis).
  - **Bento Grid Sensor Layout** with monospace telemetry and sparkline micro-trend indicators.
  - **Settings Hub (`SettingsScreen.kt`)**: Theme Switching (*Obsidian Dark, Apple Light, Industrial Brutalist, Emerald Cyber*), BLE Mesh Scanner & Node Pairing, RTSP Stream NAT configuration, and AOSP System Language Synchronization (*Tiếng Việt / English*).
  - **Analytics Center (`AnalyticsScreen.kt`)**: High-precision Bezier Area Charts (*24h / 7d / 30d / Real-time*), Radial Gauge AQI Meter, and Energy Telemetry.
  - **Account & Security Hub**: Change Password form & SMS Alert Phone Number update.

---

## 🏛️ End-to-End System Architecture

```mermaid
flowchart TD
  subgraph Peripherals["ESP32-S3 Hardware Nodes (Rooms)"]
    ENV["🌱 Environment Node
(BME680 + MQ7 + Dust PM2.5 + ST7789)"]
    ACCESS["🚪 Access Node
(RFID + Fingerprint + Keypad + Relay)"]
    CAM_NODE["📹 Camera Node
(ESP32-CAM / IP Camera RTSP)"]
  end

  subgraph Gateway["Raspberry Pi 4 Gateway (Android 15 AOSP)"]
    direction TB
    CSI_CAM["📷 CSI Camera Module (ov5647)
+ Auto-Recovery Watchdog"]
    AI_PIPE["🧠 Edge AI Pipeline
(YuNet + MobileFaceNet + MiniFASNet)"]
    MESH_CTRL["📡 Nordic BLE Mesh Proxy
& Provisioner Controller"]
    GATEWAY_SVC["⚙️ SmartHomeGatewayService
(Normalizer, Queue, State Engine)"]
    COMPOSE_UI["🖥️ Minimalist Tablet UI
(Dashboard, Analytics, Settings, Auth)"]

    CSI_CAM --> AI_PIPE
    AI_PIPE -- "ECDSA P-256 Assertion" --> GATEWAY_SVC
    MESH_CTRL <--> GATEWAY_SVC
    GATEWAY_SVC <--> COMPOSE_UI
  end

  subgraph Cloud["Cloud Infrastructure (Firebase)"]
    FS[("🔥 Cloud Firestore")]
    F_AUTH["🔐 Firebase Authentication"]
    F_STORAGE[("📦 Cloud Storage (Snapshots)")]
  end

  subgraph Clients["Mobile & Remote Clients"]
    MOBILE["📱 Android Mobile App (Java/Kotlin)"]
  end

  ENV -- "BLE Mesh Telemetry (0x02)" --> MESH_CTRL
  ACCESS -- "BLE Mesh Auth Events (0x01)" --> MESH_CTRL
  GATEWAY_SVC -- "BLE Mesh Unlock Command (0x03)" --> ACCESS
  CAM_NODE -- "Wi-Fi RTSP H.264 Stream" --> GATEWAY_SVC

  GATEWAY_SVC -- "REST / Realtime Sync" --> FS
  GATEWAY_SVC -- "Upload Snapshots" --> F_STORAGE
  MOBILE -- "Firebase Auth & Sync" --> Cloud
```

---

## 📂 Repository Structure

```
smart-home-system/
├── SmartHomeSystem/                 # Android 15 AOSP System Gateway App
│   ├── Android.bp                   # Soong AOSP Blueprint
│   ├── AndroidManifest.xml          # Privileged permissions (BLE, Camera, System Alerts)
│   ├── jni/arm64-v8a/               # Prebuilt ONNX Runtime JNI native libraries
│   ├── models/face/                 # YuNet, MobileFaceNet & MiniFASNet ONNX weights
│   ├── res_smarthome/               # High-resolution vector and graphic assets
│   ├── src/com/android/smarthome/
│   │   ├── camera/                  # CameraAccessController & YuvFrame pipeline
│   │   ├── face/                    # YuNetDetector, ArcFaceRecognizer, FacePipeline
│   │   ├── gateway/                 # SmartHomeGatewayService & WifiDataReceiver
│   │   ├── gateway/ui/              # Compose UI: Dashboard, Analytics, Settings, Theme
│   │   ├── mesh/                    # NordicMeshController, MeshVendorCodec, StateMachine
│   │   ├── security/                # FaceAssertionSigner, FaceEnrollment, OAuthBackend
│   │   └── video/                   # CameraConfigStore, OnnxInference, RtspReceiver
│   └── tests/                       # Unit & Instrument Tests for Camera, Face, Mesh
│
├── node_rfid_finger_print/          # ESP32-S3 Multi-Factor Access Control Firmware
│   ├── include/                     # Access pipeline, MFRC522, TZM1026, MPR121 headers
│   ├── src/                         # Access control pipeline, BLE Mesh handler, Keypad PIN
│   ├── test/                        # Local unit tests for Keypad & Credential store
│   └── sdkconfig.defaults           # ESP-IDF Bluetooth Mesh & NVS configuration
│
├── node_sensor_enviroment/          # ESP32-S3 Environment Telemetry Firmware
│   ├── include/                     # BME680, ST7789 LCD, BLE Mesh headers
│   ├── src/                         # Sensor sampling, display rendering, BLE Mesh transmission
│   └── sdkconfig.defaults           # ESP-IDF configuration
│
├── secure-face-access-3ddfa/        # Edge AI 3DDFA & Face Model Development Toolkit
│   ├── models/                      # Raw PyTorch & ONNX exported weights
│   └── tools/                       # Conversion, validation, and benchmarking scripts
│
└── docs/                            # Technical architecture, plans, and wiring guides
    ├── ARCHITECTURE.md              # Detailed 3-Tier System Architecture Spec
    ├── BLE_MESH_PHASES.md           # BLE Mesh Phase rollout & protocol specification
    └── superpowers/plans/           # Completed UniFace ONNX migration plans
```

---

## 🔌 Hardware Pinout & Wiring Specifications

> Both nodes are **ESP32-S3-DevKitC-1** boards. The tables below are generated from the
> single source of truth in each firmware — `node_*/include/board_pins.h` — and are
> asserted at compile time by `_Static_assert` for the analog pins.

### 1. Access Control Node (`node_rfid_finger_print` — `NODE-ACCESS-01`, mesh `0x0002`)

| Peripheral Component | ESP32-S3 Pin | Protocol / Details |
| :--- | :--- | :--- |
| **MFRC522 RFID Reader** | CS: `GPIO 10`<br>MOSI: `GPIO 11`<br>SCK: `GPIO 12`<br>MISO: `GPIO 13`<br>RST: `GPIO 14` | SPI2_HOST (3.3 V logic, IRQ unused) |
| **TZM1026 Optical Fingerprint** | ESP TX → module RX: `GPIO 16`<br>ESP RX ← module TX: `GPIO 15`<br>TOUCH_OUT: `GPIO 17` | UART1 @ **115200** baud, touch active-high |
| **MPR121 Capacitive Keypad** | SDA: `GPIO 8`<br>SCL: `GPIO 9` | Shared I2C @ 25 kHz, address `0x5A` |
| **SSD1306 0.96" OLED (128×64)** | SDA: `GPIO 8`<br>SCL: `GPIO 9` | Same shared I2C bus, address `0x3C` (fallback `0x3D`) |
| **Relay Module (Door Strike)** | Control: `GPIO 4` | **Active HIGH**, release 5000 ms after the card leaves |
| **BOOT Button** | `GPIO 0` | Hold **3 s** → RFID enrollment window (30 s)<br>Hold **5 s** → secure QR pairing window (120 s) |

### 2. Environment Sensor Node (`node_sensor_enviroment` — `NODE-ENV-01`, mesh `0x0003`)

| Peripheral Component | ESP32-S3 Pin | Protocol / Details |
| :--- | :--- | :--- |
| **CJMCU-680 / BME680** | SDA: `GPIO 8`<br>SCL: `GPIO 9` | I2C, probed at `0x76` then `0x77` |
| **MQ-7 (Carbon Monoxide)** | AO: `GPIO 2` | ADC1_CH1. This breakout exposes only VCC/GND/AO — **no MCU heater control**. Values stay `nan` until a calibration is stored. |
| **GP2Y1014AU0F (Dust PM2.5)** | LED drive: `GPIO 4` (active-low)<br>Vo: `GPIO 5` | ADC1_CH4. Fail-closed safety gate: `BOARD_GP2Y1010_ADC_SAFETY_VERIFIED=0` keeps GPIO5 out of ADC mode until the 5 V divider is physically verified. |
| **ST7789 1.3" 240×240 IPS LCD** | SDA/MOSI: `GPIO 11`<br>SCL/SCLK: `GPIO 12`<br>DC: `GPIO 13`<br>RES: `GPIO 14`<br>BLK: `GPIO 15` | SPI2_HOST, **SPI mode 3**, module has **no CS pad** (`cs_gpio_num = -1`); the RES line must be driven or every init command is lost. |
| **BOOT Button** | `GPIO 0` | Hold **5 s** → secure QR pairing window (120 s) |

> ⚠️ **DHT22 is permanently removed** from the environment node. The telemetry JSON still emits
> `"dht22"` and `"fusionStatus":"unsupported_dht22_removed"` for schema-v1 compatibility only —
> the field carries no measurement.

---

## 🧪 Bench Bring-Up Status (last verified on hardware: 2026-08-26)

Both nodes build, flash, pass their host tests, and **render a scannable pairing QR**.
This table records what the boards reported on their own serial console after the
latest flash, not what the schematic intends.

> ⚠️ **Identify the board before you flash it.** The two DevKitC-1 boards enumerate as
> `/dev/ttyACM0` and `/dev/ttyACM1` in whatever order the kernel probes them, and the
> order is *not* stable across reboots or re-plugs. Flashing them backwards is silent —
> both images boot fine, they just find no peripherals. Use the stable USB serial number
> (`ls -l /dev/serial/by-id/`) and confirm against the I²C bus scan in the boot log:
>
> | Board | USB serial (this bench) | Fingerprint in the boot log |
> |-------|-------------------------|------------------------------|
> | **ACCESS** (`node_rfid_finger_print`) | `usb-1a86_USB_Single_Serial_5B8E060942` | `ACCESS_I2C: bus scan: … answered: 0x3C` + `MFRC522: detected version=0x92` |
> | **ENV** (`smarthome_node_sensor`) | `usb-1a86_USB_Single_Serial_5B8E060829` | `BME680_I2C: BME680 detected address=0x77 chip_id=0x61` |
>
> Note the ST7789 is SPI with no read-back, so `DISPLAY_ST7789: ST7789 240x240 ready`
> prints even on a board with no panel attached. It is **not** evidence of correct
> flashing; the I²C scan is.

### Firmware & software

| Item | Status | Evidence |
|------|--------|----------|
| ACCESS host tests | ✅ 15/15 | `ctest --test-dir … --output-on-failure` |
| ENV host tests | ✅ 9/9 | same |
| Gateway JVM unit tests | ✅ 103/103 | `m SmartHomeSystemUnitTests` then `java -cp … org.junit.runner.JUnitCore …` — see *Gateway unit tests* below |
| ACCESS firmware | ✅ builds & flashes | RAM 23.4 %, Flash 85.9 %, `Wrote 1801312 bytes … at 0x00020000`, `Hash of data verified.` |
| ENV firmware | ✅ builds & flashes | RAM 22.7 %, Flash 82.5 %, `Wrote 1731136 bytes … at 0x00020000`, `Hash of data verified.` |
| **ACCESS QR pairing** | ✅ **working** | `SSD1306: SSD1306 0.96" OLED initialized at I2C address 0x3C (128x64)` → `BLE_MESH_HANDLER: Pairing QR rendered on display` → `PAIRING_FSM: Pairing started for NODE-ACCESS-01 (120s window)` |
| **ENV QR pairing** | ✅ **working** | `DISPLAY_ST7789: ST7789 240x240 ready` → `Pairing QR rendered on display` → `PAIRING_FSM: Pairing started for NODE-ENV-01 (120s window)` |
| ENV BLE Mesh + time sync | ✅ | `BLE[ready=yes] TIME[synced=yes]`, heap ≈ 188 KB free, cycle ≈ 84 ms |
| **Gateway discovers both nodes** | ✅ **working** (needs `CONFIG_BLE_MESH_PB_GATT=y`) | `BleMeshService: Found BLE node: NODE-ENV-01 [3C:0F:02:D3:F2:4E]` / `NODE-ACCESS-01 [E8:F6:0A:8A:DE:FE]` — see *Pairing discovery* below |
| AOSP `SmartHomeSystem` | ✅ builds | `#### build completed successfully ####`, `SmartHomeSystem.apk` 60.8 MB in `out/target/product/rpi4/system/priv-app/` |

### Peripherals — as reported by the boards

| Peripheral | Bus / pins | Status | Notes |
|------------|-----------|--------|-------|
| **SSD1306 OLED** | ACCESS, I²C `0x3C` | ✅ detected | 128×64, renders the pairing QR at scale 2. |
| **MFRC522 RFID** | ACCESS, SPI2 CS=10 MOSI=11 SCK=12 MISO=13 RST=14 | ✅ `detected version=0x92` | 43 dB gain. |
| **TZM1026 fingerprint** | ACCESS, UART1 TX=16 RX=15 @115200, TOUCH=17 | ✅ detected | Handshake `0xFE` valid, `user_count=4` already enrolled. |
| **BME680** | ENV, I²C `0x77` | ✅ detected, `chip_id=0x61` | T and RH valid (≈32 °C / 72 %), gas resistance valid (≈1.1–1.4 MΩ). **Pressure reads a rock-steady ≈1754 hPa**, which is outside the datasheet's 300–1100 hPa range, so it is now gated to `nan` rather than published (see below). Suspect a clone or miscalibrated module — not fixable in software. |
| **MPR121 keypad** | ACCESS, I²C `0x5A` | ⚠️ absent (`ESP_ERR_TIMEOUT`) | Node falls back to `Virtual Keypad enabled`; no physical `*010#` trigger or PIN entry. |
| **MQ-7 CO** | ENV, GPIO2 / ADC1_CH1 | ⚠️ uncalibrated | `MQ7[calibration_missing … CO=nanppm]`; raw ADC is healthy (≈470 counts / 414 mV). Needs the 600 s calibration run before any CO value is published. |
| **GP2Y1014AU0F dust** | ENV, LED GPIO4 / Vo GPIO5 / ADC1_CH4 | ⚠️ safety-gated | `DUST[safety_verified=0 UNCALIBRATED status=direct_disarmed]` — intentionally fail-closed: `BOARD_GP2Y1010_ADC_SAFETY_VERIFIED` stays `0` until the 5 V Vo swing is measured and a divider proven. Not a bug. |

### Pairing discovery — fixed 2026-08-26

Until this date the gateway **could never see either node**, so QR pairing could not
start no matter how good the QR render was. Both `sdkconfig.defaults` carried
`# CONFIG_BLE_MESH_PB_GATT is not set`, so the nodes only ran the PB-ADV bearer and
only emitted the *Unprovisioned Device Beacon* (AD type `0x2B`). That beacon carries
no 16-bit service UUID. The AOSP gateway provisions through the Nordic Android Mesh
SDK, which is **PB-GATT/Proxy only** — `BleMeshService.startScanning()` filters on the
Mesh Provisioning Service `0x1827` and the Mesh Proxy Service `0x1828`, and
`NordicMeshController.acceptScanResult()` reads the node's 16-byte device UUID out of
the `0x1827` *service data*. A PB-ADV-only node can never match either filter.

The failure was completely silent on both sides:

* the firmware logged `enabling provisioning bearers PB-ADV=1 PB-GATT=1` and
  `provisioning enable complete error=0 ready=1`, because
  `esp_ble_mesh_node_prov_enable()` masks off bearers the build does not support and
  still returns `ESP_OK`;
* the gateway logged `Started BLE Mesh scanning for unprovisioned nodes` and then
  nothing, with `dumpsys bluetooth_manager` showing `Total number of results: 0` after
  464 s of `SCAN_MODE_LOW_LATENCY` scanning.

Fix: `CONFIG_BLE_MESH_PB_GATT=y` on both nodes, plus a `#error` guard in each
`ble_mesh_handler.c` so a future config change cannot silently reintroduce a node that
can never be paired. Verified after re-flash:

```
# host BLE scan — both nodes now advertise 0x1827 with their real device UUID
('3C:0F:02:D3:F2:4E', 'NODE-ENV-01',    -46, ['00001827-…'], {'00001827-…': 'dddd00000000000000003c0f02d3f24e0000'})
('E8:F6:0A:8A:DE:FE', 'NODE-ACCESS-01', -58, ['00001827-…'], {'00001827-…': 'dddd0000000000000000e8f60a8adefe0000'})

# gateway logcat — both nodes discovered
I BleMeshService: Found BLE node: NODE-ENV-01 [3C:0F:02:D3:F2:4E] (rssi: -41 dBm, proxy: false)
I BleMeshService: Found BLE node: NODE-ACCESS-01 [E8:F6:0A:8A:DE:FE] (rssi: -31 dBm, proxy: false)
I BleMeshService: Mesh candidate address=3C:0F:02:D3:F2:4E proxy=false
```

> ⚠️ **The manifest must keep `neverForLocation` on `BLUETOOTH_SCAN`.** Without that flag
> the platform treats every BLE scan as location-deriving, so whenever the device's
> location toggle is off (`settings get secure location_mode` == 0) it silently drops
> every scan result — no exception, no `onScanFailed`, just `Total number of results: 0`
> in `dumpsys bluetooth_manager`, and pairing can never start with nothing in the log to
> say why. The flag is now declared (fixed 2026-08-26) and both `ACCESS_FINE_LOCATION`
> and `ACCESS_COARSE_LOCATION` were dropped with it: the app calls no location API
> anywhere, so the disavowal is accurate and discovery no longer depends on the
> location toggle. Verify it survives any manifest edit with:
>
> ```bash
> aapt2 dump permissions .../SmartHomeSystem.apk | grep BLUETOOTH_SCAN
> # uses-permission: name='android.permission.BLUETOOTH_SCAN' usesPermissionFlags='neverForLocation'
> ```
>
> Reporting is sparse (first hit 8–60 s after the scan starts) because the Pi 4's BLE and
> Wi-Fi share one radio. The node's pairing window is 120 s, which is enough, but do not
> expect an instant hit.

**Net answer to "can it generate a QR and is data being transmitted?"** — Yes on the QR:
both nodes render a scannable `SH1:` code and open a 120 s pairing window. Since the
PB-GATT fix the gateway also **discovers both nodes**, so the QR can now actually be
acted on; before it, the pairing window always expired unseen. Telemetry transport is up
(BLE Mesh ready, SNTP synced, ~84 ms/cycle); the ENV node publishes real temperature,
humidity and gas resistance. Pressure, CO and dust still carry `nan` — the first because
the module is out of spec, the other two because they are deliberately withheld until
calibrated. End-to-end vendor-model telemetry still requires completing a provisioning
run from the tablet camera.

### 32-character SSID rejected by the ACCESS node — fixed 2026-08-26

The same failure shape as the QR cliff below, on the other side of the pairing
handshake, and this one was reachable with no unusual configuration at all.

`provisioning_parser.c` is byte-identical on both nodes. Its `parse_field()`
refuses a field whose length is `>= destination_size`, because the destination
must also hold the NUL:

```c
if (length < minimum_length || length >= destination_size || ...) return false;
```

The destination sizes come from `app_config_t` in each node's `nvs_config.h`,
and the two nodes disagreed:

| | `wifi_ssid` | longest SSID accepted |
|---|---|---|
| `node_sensor_enviroment` | `char wifi_ssid[33]` | 32 — correct |
| `node_rfid_finger_print` | `char wifi_ssid[32]` | **31** |

IEEE 802.11-2020 §7.3.2.1 makes an SSID up to **32 octets**. So a home whose
Wi-Fi name is exactly 32 characters long — legal, and not rare among ISP-default
SSIDs — could pair `NODE-ENV-01` off its QR and would watch `NODE-ACCESS-01`
fail every time. The node cannot say *which field* was wrong.
`provisioning_parse_config()` returns a single `bool`, so the handler can only
answer `MESH_VND_CFG_STATUS_BAD_CONTENT` (0x04) — the tablet shows
"Node từ chối: nội dung cấu hình không hợp lệ" and nothing more. That does at
least separate it from a decrypt failure or a node out of range, but it gives
the operator no way to guess that the SSID is one character too long.

The truncation was in a second place too. `wifi_manager_connect()` on the ACCESS
node did

```c
strlcpy((char *)wifi_config.sta.ssid, ssid, sizeof(wifi_config.sta.ssid));
```

`sta.ssid` is 32 octets and `strlcpy` always writes a NUL, so even a 32-character
SSID that got past the parser would have been cut to 31 and the join would have
failed against an AP that really does exist. `esp_wifi` reads `sta.ssid` as 32
octets and needs no terminator, so the copy is now length-checked and exact —
matching what `node_sensor_enviroment/src/wifi_manager.c` already did.

Both fixes are pinned by `test_config_ssid_length_boundary()`, added to
`test_prov_seal.c` on **both** nodes: it walks every SSID length from 1 to 32,
asserts the parse succeeds and round-trips, and asserts 33 is still refused.
Reverting `wifi_ssid` to `[32]` makes it abort at the 32-octet case, so it really
does cover the bug it was written for.

> `nvs_config.c` stores each field with its own `nvs_set_str` / `nvs_get_str`
> key, not as one blob, so widening the array needs no NVS migration.

### Provisioning field bounds no longer drift across the mesh — fixed 2026-08-26

Found while sweeping for more of the above. The gateway validated identifiers
with `Regex("[A-Za-z0-9][A-Za-z0-9_-]{0,127}")` — up to **128** characters —
while the nodes store `node_id[64]` and `room_id[64]`, i.e. 63 usable. `authKey`
had no length check on the gateway at all, and nothing anywhere compared the
assembled plaintext against the `message_length > 255` ceiling in
`provisioning_parse_config()`.

Nothing overflows — the firmware fails closed on every one of these, and answers
`MESH_VND_CFG_STATUS_BAD_CONTENT`. The problem is that the answer is the same
byte for all of them: an over-long room id was indistinguishable from a bad
gateway IP or a short auth key, and the credentials had already gone over the
air before anyone found out.

`MeshConfigSealer.sealConfig()` now checks each field against bounds mirrored
from `provisioning_parser.c` and `nvs_config.h` before it encrypts anything, and
throws with the offending field and its length named. `QrProvisioningCoordinator`
already caught `RuntimeException` around the encode; it now surfaces
`error.message` instead of just the exception class, so the operator sees
*which* field was wrong. The messages carry lengths only, never values, so no
credential reaches the UI or the log.

| field | node slot | accepted |
|---|---|---|
| `ssid` | `wifi_ssid[33]` | 1–32 |
| `password` | `wifi_pass[64]` | 8–63 |
| `gatewayIp` | `gateway_ip[16]` | 7–15 |
| `nodeId` | `node_id[64]` | 1–63 |
| `roomId` | `room_id[64]` | 1–63 |
| `authKey` | `auth_key[65]` | 32–64 |
| whole plaintext | `plaintext_buf[256]` | ≤ 255 |

`MeshConfigSealerTest.testSealConfigRejectsFieldsTheNodeCannotStore()` pins every
bound, and asserts a full 32-octet SSID is *accepted* so the check can never be
tightened past what the standard allows.

> Adding the bounds broke five existing tamper tests, which is itself the point:
> they had been sealing `"PASS"` (4 chars) and `"K1"` (2 chars) — values the node's
> parser would have rejected outright. They exercise GCM, not the bounds, so they
> now use the shortest genuinely provisionable inputs.

### QR node-id length cliff — fixed 2026-08-26

A second, still-latent way the QR could never appear. `prov_qr.h` declared

```c
#define PROV_QR_MAX_NODEID_LEN 16
#define PROV_QR_MAX_LEN 49          /* hardcoded literal */
```

but the string `prov_qr_format()` builds is
`"SH1:" (4) + type (3) + ":" (1) + node id + ":" (1) + Base32 OOB (26)`, i.e. **51** bytes
at the full 16-character node id. So every id of 15 or 16 characters passed
`is_valid_node_id()` and was then refused two lines later by
`if (needed > PROV_QR_MAX_LEN)`. `prov_qr_format()` returns a bare `false`, the pairing
FSM has nothing to display, and the node comes up unpairable with **no log line naming
the length** — the same silence as the PB-GATT bug above.

Nothing had tripped it because the shipped ids sit one character under the cliff:
`NODE-ACCESS-01` and `NODE-ENV-01` are 14 and 11 characters. The host test that claimed
to cover "the longest payload the pairing FSM can produce" also used a 14-character id,
so it agreed with the bug.

Fix: derive the bound instead of writing it down, in both nodes' `prov_qr.h`:

```c
#define PROV_QR_MAX_LEN (4 + 3 + 1 + PROV_QR_MAX_NODEID_LEN + 1 + PROV_QR_BASE32_LEN)
```

Every buffer is declared `PROV_QR_MAX_LEN + 1`, so they grow with it. `test_prov_seal.c`
now walks node-id lengths 1..16 through `prov_qr_format()` → `prov_qr_parse()` and checks
17 is rejected; `test_qr_render.c` carries a payload with a genuinely 16-character id, and
`qr_decode_roundtrip` feeds the resulting matrix to an independent decoder — 51 characters
still encode inside a Version 3 / ECC-M symbol (29×29) because the whole alphabet
(`A-Z`, `0-9`, `-`, `:`) stays in QR alphanumeric mode. On the gateway side
`QrPairingCodecTest` pins the same 1..16 range, so the two halves cannot drift apart from
either direction.

> 💡 This is why `is_valid_node_id()` rejects lowercase and underscores. Either one forces
> qrcodegen into byte mode, whose Version 3 / ECC-M capacity is 32 bytes — a 51-byte
> payload would no longer fit and the encode would fail, again silently.

---

## 🚀 Build, Flash & Deployment Guide

### A. ESP32 Peripheral Nodes (ESP-IDF 5.3.2 / PlatformIO)

> 🧭 **Use the PlatformIO virtualenv binary `~/.platformio/penv/bin/pio`.** A `pio` on `PATH`
> from a system package resolves a different Python and fails on this project.
>
> 🔌 **Serial port mapping on this bench** (verified by reading the boot banner, not by guessing):
> `/dev/ttyACM0` = **ACCESS** node, `/dev/ttyACM1` = **ENV** node. Confirm before every flash with
> `pio device list` — the mapping follows USB enumeration order, not the board.
>
> 📍 **Flash offset:** the `espressif32` builder mis-derives the app upload offset as
> `0x210000` (the `ota_0` slot) while the bootloader boots `factory` at `0x20000`.
> Each node wires a post-script in its `platformio.ini` to put it back:
> ACCESS → `extra_scripts = post:scripts/fix_espidf_upload_offset.py`;
> ENV → `board_upload.offset_address = 0x20000` + `extra_scripts = post:fix_app_upload_offset.py`.
> **Do not remove those hooks** — without them a flash "succeeds" and the board keeps
> running the previous firmware.

```bash
# Host unit tests first (no hardware needed)
cd node_rfid_finger_print/test && rm -rf build \
  && cmake -S . -B build && cmake --build build -j8 && ctest --test-dir build --output-on-failure
cd ../../node_sensor_enviroment/test && rm -rf build \
  && cmake -S . -B build && cmake --build build -j8 && ctest --test-dir build --output-on-failure

# 1. Build and flash the Access Control Node.
#    NEVER use /dev/ttyACM0 or /dev/ttyACM1: the two boards do not enumerate in a
#    stable order across replugs and reboots, and flashing the wrong one is a SILENT
#    failure -- both images boot, the node just finds none of its peripherals.
#    Always address a board by its fixed USB serial.
cd ../../node_rfid_finger_print
~/.platformio/penv/bin/pio run
~/.platformio/penv/bin/pio run -t upload \
  --upload-port /dev/serial/by-id/usb-1a86_USB_Single_Serial_5B8E060942-if00

# 2. Build and flash the Environment Sensor Node
cd ../node_sensor_enviroment
~/.platformio/penv/bin/pio run
~/.platformio/penv/bin/pio run -t upload \
  --upload-port /dev/serial/by-id/usb-1a86_USB_Single_Serial_5B8E060829-if00

# Monitor serial output (expect "Hash of data verified." then a 0x20000 boot):
~/.platformio/penv/bin/pio device monitor -b 115200 \
  --port /dev/serial/by-id/usb-1a86_USB_Single_Serial_5B8E060942-if00
```

A good flash ends with `Wrote … at 0x00020000` and `Hash of data verified.`, and the node's
next boot logs `boot: Loaded app from partition at offset 0x20000`.

---

### B. Gateway System App (AOSP Android 15 on Raspberry Pi 4)

> 🧱 **Soong only.** The app is a `priv-app` built by the AOSP tree via `Android.bp`.
> `app/build.gradle` is kept only so an IDE can index the sources; **it is not the
> shipping build** and its `res/` tree is a mirror of the real `res_smarthome/`.
>
> 🎯 **Lunch combo:** `aosp_rpi4-bp1a-userdebug` — it **must match the release config
> the device image was built with**. The running Pi 4 reports
> `ro.build.id=BP1A.250505.005`, `ro.build.version.sdk=35`, `ro.build.version.codename=REL`.
>
> ⛔ **Do not switch to `aosp_rpi4-trunk_staging-userdebug`.** It is tempting because
> `device/brcm/rpi4/AndroidProducts.mk` lists only the `trunk_staging` combos in
> `COMMON_LUNCH_CHOICES` — but that variable is only the interactive `lunch` menu, not a
> whitelist. `bp1a` is a real, separately selectable `TARGET_RELEASE`
> (`build/release/release_configs/bp1a.textproto`). `trunk_staging` leaves the SDK
> **unfinalized**, so the APK declares the `Baklava` codename and the device's
> PackageManager silently rejects it at boot scan:
>
> ```
> W PackageManager: Failed to parse /system/priv-app/SmartHomeSystem:
>     Requires development platform Baklava but this is a release platform.
> W PackageManager: System package com.android.smarthome no longer exists;
>     its data will be wiped
> ```
>
> The failure mode is nasty: the APK pushes fine, `am start` appears to work before the
> reboot, and only after the next boot does the package vanish from `pm list packages`
> **and lose its `/data` directory**. Verify with `adb shell getprop ro.build.id` before
> building.
>
> 🚧 **`ALLOW_MISSING_DEPENDENCIES=true` is required.** `device/brcm/rpi4/aosp_rpi4.mk`
> lists `com.android.ranging` in `PRODUCT_PACKAGES`, which this tree does not provide;
> without the flag `ckati` aborts during product config with
> `includes non-existent modules in PRODUCT_PACKAGES` — a tree-level issue, not an app one.

#### Step 1: Sync Source Code to AOSP Tree
```bash
rsync -av --exclude='.git' --exclude='out' --exclude='.gradle' \
  /home/huynn/smart_home/SmartHomeSystem/ \
  /home/huynn/aosp/source/packages/apps/SmartHomeSystem/
```

#### Step 2: Compile with Soong Build System
```bash
cd /home/huynn/aosp/source
source build/envsetup.sh
lunch aosp_rpi4-bp1a-userdebug   # must match ro.build.id on the device (BP1A…)
ALLOW_MISSING_DEPENDENCIES=true m SmartHomeSystem

# Equivalent one-liner (the script now pins the same combo and flag):
bash scripts/build_smarthome.sh SmartHomeSystem
```

Only one Soong process may run at a time: it holds `out/.lock`, and a second `m`
fails with `Tried to lock out/.lock, but timed out polling every 1s until 10s`.
That is a queueing message, not a build error — check with
`fuser -v /home/huynn/aosp/source/out/.lock` and wait for the running build.

Artifact:
`out/target/product/rpi4/system/priv-app/SmartHomeSystem/SmartHomeSystem.apk`

#### Step 3: Deploy Over Wi-Fi to Raspberry Pi 4
Connect your development machine and Raspberry Pi 4 to the same local network:
```bash
# From the repo (pushes APK + odex/vdex, chcon's it, regrants runtime perms,
# then restarts DashboardActivity):
bash /home/huynn/smart_home/deploy_aosp.sh 192.168.16.122:33973

# Or the AOSP-tree helper:
bash /home/huynn/aosp/source/scripts/install_smarthome.sh 192.168.16.122
```
The adb port is assigned by the device and changes across reboots — run
`adb connect <ip>:<port>` and confirm with `adb devices` before deploying.

#### Step 4: Verify Live Status & Capture Screenshot
```bash
DEV=192.168.16.122:33973

# Real-time AI face recognition & camera logs:
adb -s $DEV logcat -d | grep -E "FacePipeline|CameraAccess|YuNet" | tail -n 30

# QR provisioning path (scanner -> Sealed v2 OP_SET_CONFIG):
adb -s $DEV logcat -d | grep -E "QrProvisioning|MeshConfigSealer|NordicMesh" | tail -n 40

# Capture live screen:
adb -s $DEV exec-out screencap -p > /tmp/rpi4_live_screen.png
```

#### Gateway unit tests

`SmartHomeSystemUnitTests` is a `java_test_host` module — a plain JVM run, no device and no
emulator. It builds alongside the app:

```bash
cd /home/huynn/aosp/source
bash scripts/build_smarthome.sh SmartHomeSystemUnitTests

CP=out/host/linux-x86/testcases/SmartHomeSystemUnitTests/SmartHomeSystemUnitTests.jar
CP=$CP:out/soong/.intermediates/external/kotlinc/kotlin-stdlib/linux_glibc_common/local-combined/kotlin-stdlib.jar
CP=$CP:out/soong/.intermediates/prebuilts/misc/common/json/json-prebuilt/linux_glibc_common/local-combined/json-prebuilt.jar
CP=$CP:out/soong/.intermediates/external/junit/junit/linux_glibc_common/javac/junit.jar
CP=$CP:out/soong/.intermediates/external/hamcrest/hamcrest-core/hamcrest/linux_glibc_common/javac/hamcrest.jar

CLASSES=$(unzip -l "${CP%%:*}" | grep -oP 'com/android/smarthome/\S+Test\.class' \
          | sed 's#/#.#g; s#\.class##' | sort -u | tr '\n' ' ')
prebuilts/jdk/jdk21/linux-x86/bin/java -cp "$CP" org.junit.runner.JUnitCore $CLASSES
# OK (103 tests)
```

> ⚠️ **Anything a test touches must be listed in the module's `srcs`.** The module is a
> pure JVM target: it has no `android.*` classes and no app dependencies on its classpath,
> so a test whose subject is missing fails with `package <X> does not exist` and the whole
> module stops compiling — every other test in it stops running too, silently, because
> `m SmartHomeSystem` still succeeds.
>
> That is exactly what had happened to `QrCodeScannerTest`: its subject, `QrCodeScanner`,
> pulls in `android.graphics.Bitmap` and ZXing and so can never be listed. Fixed on
> 2026-08-26 by splitting the pure wire-format half into
> `camera/QrPairingCodec.kt` (`ParsedQrPayload`, `parseQrData`, `isValidNodeId`,
> `decodeBase32`) with `QrCodeScanner` keeping only the frame decoding and delegating.
> Keep new parsing logic in `QrPairingCodec` — moving it back into `QrCodeScanner` drops
> it out of the test build again.

---

## 🔁 Sequence Diagram — Hiểu hệ thống theo từng luồng chạy thật

Phần này mô tả **đường đi thật của dữ liệu và lệnh** giữa 3 khối code trong repo:
`SmartHomeSystem/` (Gateway AOSP Android 15), `node_sensor_enviroment/` (ESP32-S3 đo môi trường,
mesh addr `0x0003`) và `node_rfid_finger_print/` (ESP32-S3 kiểm soát cửa, mesh addr `0x0002`).

### 🎭 Các thành phần tham gia

| Ký hiệu | Thành phần | File nguồn chính |
|---|---|---|
| `UI` | Jetpack Compose Dashboard / Account | `SmartHomeApp.kt`, `DashboardActivity.kt` |
| `Ctrl` | `SmartHomeController` (state holder, main-thread) | `gateway/ui/SmartHomeController.kt` |
| `GW` | `SmartHomeGatewayService` (bound service, `httpExecutor`) | `gateway/SmartHomeGatewayService.kt` |
| `RX` | `WifiDataReceiver` — HTTP server cổng `8080` | `gateway/WifiDataReceiver.kt` |
| `Auth` | `IngestAuthenticator` — HMAC-SHA256 + chống replay | `gateway/IngestAuthenticator.kt` |
| `Mesh` | `BleMeshService` + `MeshVendorCodec` (CID `0x02E5`) | `mesh/BleMeshService.kt` |
| `Env` | Node môi trường `0x0003` (BME680 / MQ-7 / GP2Y1010) | `node_sensor_enviroment/src/main.c` |
| `Acc` | Node cửa `0x0002` (RC522 / TZM1026 / MPR121 / Relay) | `node_rfid_finger_print/src/main.c` |
| `FB` | Firebase Firestore + Realtime DB | `firebase/FirebaseSyncService.kt` |

---

### 1️⃣ Luồng telemetry môi trường (Node `0x0003` → Gateway → Cloud)

Node đo cảm biến **mỗi 1000 ms** (`TELEMETRY_INTERVAL_MS`), ký HMAC-SHA256 rồi POST lên Gateway.
Điểm quan trọng: **màn hình ST7789 tại node luôn cập nhật kể cả khi mất Wi-Fi** — đây là thiết kế
"local-first", mạng chỉ là đường phụ.

```mermaid
sequenceDiagram
    autonumber
    participant Env as Node Env (0x0003)
    participant Auth as IngestAuthenticator
    participant RX as WifiDataReceiver :8080
    participant GW as SmartHomeGatewayService
    participant Ctrl as SmartHomeController
    participant UI as Dashboard (Compose)
    participant FB as Firebase

    loop Mỗi 1000 ms
        Env->>Env: mq7_read() + bme680_i2c_read() + gp2y1010au0f_get_reading()
        Env->>Env: nvs_config_next_sequence() — seq bền vững qua reboot
        Env->>Env: ST7789 render ngay (không chờ mạng)
        alt Đã provisioned và Wi-Fi online
            Env->>Env: ingest_auth_sign(auth_key, json)
            Note right of Env: X-Auth-Timestamp / X-Auth-Nonce / X-Auth-Signature
            Env->>RX: POST http://GW:8080/api/readings
            RX->>Auth: verify(timestamp, nonce, signature, body)
            Auth->>Auth: Lệch đồng hồ ≤ 300s? Nonce chưa dùng? HMAC khớp?
            alt Hợp lệ
                Auth-->>RX: OK (ghi nonce vào cache 10.000 slot)
                RX->>GW: onReadingAccepted(reading)
                GW->>Ctrl: cập nhật state
                Ctrl->>UI: recompose thẻ cảm biến
                GW->>FB: enqueue homes/{homeId}/nodes/{nodeId}/readings
            else Sai chữ ký / trùng nonce / lệch giờ
                Auth-->>RX: REJECT
                RX-->>Env: HTTP 401 (bản tin bị bỏ)
            end
        else Chưa provisioned hoặc mất Wi-Fi
            Env->>Env: Bỏ qua bước gửi, vòng lặp tiếp tục
        end
    end
```

---

### 2️⃣ Luồng mở cửa tại chỗ (RFID / vân tay / PIN — hoàn toàn offline)

Node cửa **tự quyết định** mở khóa, không cần Gateway. Gateway chỉ nhận thông báo trạng thái
qua BLE Mesh (opcode `0x04`, group `0xC001`) để hiển thị.

```mermaid
sequenceDiagram
    autonumber
    participant User as Người dùng
    participant Acc as Node Cửa (0x0002)
    participant Store as credential_store (NVS)
    participant Pin as pin_store (PBKDF2)
    participant Relay as Relay khóa điện
    participant Mesh as BLE Mesh 0xC001
    participant GW as Gateway

    User->>Acc: Quẹt thẻ RC522 / đặt vân tay TZM1026
    Acc->>Store: HMAC-SHA256(UID) → so khớp hash đã lưu
    Note right of Store: Chỉ lưu HMAC, không bao giờ lưu UID gốc
    alt Credential khớp
        alt PIN cửa đang BẬT (pin_store_door_enabled)
            Acc->>User: Yêu cầu nhập PIN trên MPR121
            User->>Acc: Nhập PIN
            Acc->>Pin: pin_store_verify_door(pin)
            Pin->>Pin: PBKDF2-HMAC-SHA256, 20.000 vòng, salt riêng từng slot
            alt PIN sai
                Pin-->>Acc: FAIL → tăng bộ đếm, khóa lũy tiến 60s → 900s
                Acc->>Mesh: publish ACCESS_STATUS (DENIED)
                Acc->>User: Từ chối
            else PIN đúng
                Pin-->>Acc: OK
                Acc->>Relay: relay_hold_on_while_card_present()
            end
        else PIN cửa đang TẮT
            Acc->>Relay: relay_hold_on_while_card_present()
        end
        Relay-->>User: Cửa mở
        Acc->>Mesh: publish ACCESS_STATUS (GRANTED, sequence++)
        Mesh-->>GW: Gateway cập nhật lịch sử ra vào
    else Không khớp
        Acc->>Mesh: publish ACCESS_STATUS (DENIED)
        Acc->>User: Báo từ chối trên SSD1306
    end
```

---

### 3️⃣ Luồng lệnh từ Dashboard xuống node cửa (dual-path: BLE Mesh **và** HTTP)

Gateway gửi song song hai đường để chịu lỗi: nếu BLE Mesh chưa sẵn sàng thì HTTP LAN vẫn tới nơi,
và ngược lại. Node dùng `command_dedupe_accept()` để **không thực thi hai lần** cùng một lệnh `*NNN#`
trong cửa sổ chống trùng.

```mermaid
sequenceDiagram
    autonumber
    participant UI as Dashboard / Account
    participant Ctrl as SmartHomeController
    participant GW as SmartHomeGatewayService
    participant Mesh as BleMeshService
    participant Acc as Node Cửa (0x0002)

    UI->>Ctrl: submitKeypadCommand("*000#")
    Ctrl->>Ctrl: state = "Đang gửi lệnh…" (main thread)
    Ctrl->>GW: onCommandDispatch("node_access_01", "*000#")
    par Đường BLE Mesh
        GW->>Mesh: sendKeypadCommand(0x0002, OP_KEYPAD_CMD 0x05)
        Mesh->>Acc: Vendor model message (CID 0x02E5)
    and Đường HTTP LAN
        GW->>Acc: POST http://node:80/api/keypad {"cmd":"*000#"}
    end
    Acc->>Acc: command_dedupe_accept("*000#") — chặn bản sao đến sau
    Acc->>Acc: execute_virtual_command("*000#")
    Acc->>Acc: Mở cửa sổ ghi danh RFID 30s + hiện hướng dẫn SSD1306
    Acc->>Mesh: publish_keypad_result(GRANTED)
    Mesh-->>GW: ACCESS_STATUS
    GW-->>Ctrl: callback(success, detail)
    Ctrl->>Ctrl: mainHandler.post { cập nhật state }
    Ctrl->>UI: Hiện "Đã mở chế độ ghi danh thẻ"
```

#### 📋 Bảng lệnh bàn phím ảo (`execute_virtual_command`)

| Lệnh | Ý nghĩa | Hành vi tại node |
|---|---|---|
| `*000#` | Ghi danh thẻ RFID | Mở cửa sổ quét RC522 trong 30s |
| `*001#` | Ghi danh vân tay | Quy trình 3 bước trên TZM1026 |
| `*002#` | Cho phép ghi danh khuôn mặt | Ủy quyền cho pipeline Face AI trên Gateway |
| `*003#` | Đổi PIN cửa | Nhắc nhập PIN cửa mới |
| `*004#` | Đổi PIN master | Nhắc nhập PIN quản trị mới |
| `*005#` | Xóa credential tại chỗ | Mở cửa sổ 30s quét thẻ/vân tay cần xóa |
| `*006#` | Đổi PIN khách | PIN khách dùng **một lần** rồi tự hủy |
| `*007#` | Bật/tắt yêu cầu PIN cửa | Đảo `pin_store_door_enabled()` |
| `*008#` | Health check | Chạy `PIN_COMMAND_HEALTH` |
| `*009#` | Khóa khẩn cấp | `relay_force_off()` ngắt điện relay |
| `UNLOCK` / `1` | Mở khóa từ xa | `relay_hold_on_while_card_present()` |
| `LOCK` / `0` | Khóa từ xa | `relay_force_off()` |

---

### 4️⃣ Luồng "Làm mới danh sách" và xóa credential trong mục Account

> 🐞 **Đây chính là luồng gây crash app khi bấm nút "Làm mới / Refresh List" — đã được sửa.**
> `SmartHomeGatewayService` trả kết quả từ **thread pool HTTP**, trong khi callback ở UI lại gọi
> `Toast.makeText(...).show()` và ghi state Compose — cả hai đều bắt buộc chạy trên main looper.
> Nay `SmartHomeController.fetchNodeCredentials()` / `deleteNodeCredential()` đã `mainHandler.post { }`
> trước khi gọi callback, đúng theo mẫu sẵn có của `submitKeypadCommand`.

```mermaid
sequenceDiagram
    autonumber
    participant UI as Account Screen
    participant Ctrl as SmartHomeController
    participant GW as SmartHomeGatewayService
    participant Pool as httpExecutor (background)
    participant Acc as Node Cửa :80
    participant Main as Main Looper

    rect rgb(235, 245, 255)
    Note over UI,Main: A. Bấm "🔄 Làm mới danh sách"
    UI->>Ctrl: fetchNodeCredentials { rfids, fps, err -> ... }
    Ctrl->>Ctrl: Bọc callback bằng mainHandler.post
    Ctrl->>GW: onFetchCredentials(onMain)
    GW->>Pool: httpExecutor.execute { }
    Pool->>Acc: GET /api/credentials (timeout 1200 ms)
    alt Node phản hồi 2xx
        Acc-->>Pool: {"rfid_credentials":[…], "fingerprint_credentials":[…]}
        Pool->>Pool: Parse JSON → List<AccessCredentialItem>
        Pool->>Main: post { callback(rfids, fps, null) }
    else Node offline / timeout
        Pool->>Main: post { callback([], [], "Node offline hoặc chưa kết nối Wi-Fi") }
    end
    Main->>UI: isLoadingCredentials = false; cập nhật danh sách; Toast (an toàn)
    end

    rect rgb(255, 240, 240)
    Note over UI,Main: B. Xóa một credential (bắt buộc nhập PIN)
    UI->>UI: Mở hộp thoại xác nhận + ô nhập PIN
    UI->>Ctrl: deleteNodeCredential(type, index, id, pin) { ok, msg -> ... }
    Ctrl->>GW: onDeleteCredential(…, onMain)
    GW->>Pool: httpExecutor.execute { }
    Pool->>Acc: POST /api/credentials/delete {"type","index","id","pin"}
    Acc->>Acc: pin_store_verify_door / verify_master
    alt PIN hợp lệ
        Acc-->>Pool: 200 OK → xóa khỏi NVS
        Pool->>Main: post { callback(true, null) }
        Main->>UI: Xóa khỏi danh sách + Toast thành công
    else PIN sai
        Acc-->>Pool: 4xx
        Pool->>Main: post { callback(false, "Sai mã PIN bảo mật") }
        Main->>UI: Giữ hộp thoại, hiện lỗi PIN
    end
    end
```

---

### 5️⃣ Luồng mở khóa bằng khuôn mặt (challenge–response có chữ ký)

Toàn bộ AI chạy tại Gateway (YuNet → MobileFaceNet → MiniFASNet). Node cửa **không nhận embedding**,
chỉ nhận một khẳng định đã ký và tự xác minh trước khi cấp điện relay.

```mermaid
sequenceDiagram
    autonumber
    participant Cam as Camera / RTSP
    participant Face as FacePipelineController
    participant GW as Gateway
    participant Mesh as BLE Mesh
    participant Acc as Node Cửa (0x0002)
    participant Relay as Relay

    Cam->>Face: Khung hình YUV
    Face->>Face: YuNet phát hiện + căn chỉnh 5 điểm mốc
    Face->>Face: MiniFASNet PAD — chống ảnh/màn hình giả mạo
    Face->>Face: MobileFaceNet → vector 512-D
    Face->>Face: So khớp cosine với kho embedding mã hóa AES-GCM (Keystore)
    alt Khớp và vượt ngưỡng đồng thuận thời gian
        Acc->>Mesh: FACE_CHALLENGE_REQUEST (nonce 16 byte)
        Mesh-->>GW: Chuyển tiếp challenge
        GW->>GW: Ký nonce bằng ECDSA P-256 (khóa riêng phần cứng)
        GW->>Mesh: FACE_ASSERTION (nonce + chữ ký + keyId)
        Mesh->>Acc: Chuyển tiếp assertion
        Acc->>Acc: Xác minh chữ ký + nonce khớp + chưa hết hạn
        alt Hợp lệ
            Acc->>Relay: Mở khóa
            Acc->>Mesh: ACCESS_STATUS (GRANTED)
        else Chữ ký sai
            Acc->>Mesh: ACCESS_STATUS (DENIED)
        end
    else Không khớp hoặc PAD phát hiện giả mạo
        Face->>GW: Bỏ qua khung hình, không phát challenge
    end
```

---

### 6️⃣ Luồng cấp phát cấu hình Wi-Fi bảo mật qua mã QR & BLE Mesh (`OP_SET_CONFIG` Sealed v2)

> 🔐 **Bảo mật tuyệt đối thông tin Wi-Fi (Zero-Plaintext Guarantee):**
> SSID và Mật khẩu Wi-Fi **không bao giờ xuất hiện dưới dạng bản rõ trên sóng BLE hay trong log hệ thống**.
> Khóa mã hóa `K_seal` được dẫn xuất bằng **HKDF-SHA256** từ bí mật **Static OOB ngẫu nhiên (16-byte)** được hiển thị độc quyền dưới dạng **mã QR trên màn hình vật lý của Node** (SSD1306 / ST7789).
> Gói cấu hình được mã hóa xác thực bằng **AES-256-GCM** (payload `0x02`, nonce 12B, tag 16B).

```mermaid
sequenceDiagram
    autonumber
    participant Node as Node ESP32-S3 (Display)
    participant Cam as Camera + ZXing
    participant UI as RoomDetail / WifiDialog
    participant GW as SmartHomeGatewayService
    participant Mesh as Nordic BLE Mesh
    participant NVS as NVS Flash

    Note over Node: Node khởi động chưa cấu hình / hoặc bấm *010#
    Node->>Node: pairing_fsm_start(): Sinh OOB 16B ngẫu nhiên (esp_fill_random)
    Node->>Node: prov_qr_format(): "SH1:<TYPE>:<NODEID>:<BASE32_OOB>"
    Node->>Node: Render QR lên màn hình (SSD1306 2px/mod / ST7789 6px/mod)
    Node->>Mesh: Bật PB-GATT Unprovisioned Beacon (Static OOB 120s timer)

    UI->>Cam: Mở Camera quét mã QR trên màn hình Node
    Cam->>Cam: PlanarYUVLuminanceSource (Y-plane) → ZXing MultiFormatReader
    Cam-->>UI: Giải mã chuỗi QR: SH1:TYPE:NODEID:BASE32_OOB
    UI->>UI: Người dùng nhập SSID & Mật khẩu Wi-Fi (FLAG_SECURE, CharArray)

    UI->>GW: provisionBleNodeWithQr(payload, ssid, pass, roomId)
    GW->>GW: MeshConfigSealer.deriveKey(OOB, UUID) → K_seal (HKDF-SHA256)
    GW->>GW: MeshConfigSealer.sealConfig(...) → [0x02][Nonce 12B][Ciphertext][Tag 16B]
    GW->>GW: Zeroize ngay mảng ký tự mật khẩu & plaintext

    GW->>Mesh: Provisioning qua PB-GATT với Static OOB Auth
    Mesh->>Node: BLE Mesh Provisioning Exchange
    Node->>Node: Xác thực Static OOB thành công → Gán Unicast Address (0x0002 / 0x0003)

    GW->>Mesh: OP_SET_CONFIG (0x01, CID 0x02E5) với sealed payload (0x02)
    Mesh->>Node: Gửi bản tin Vendor Model
    Node->>Node: prov_seal_derive_key(OOB, UUID) → K_seal
    Node->>Node: prov_seal_open() → AES-256-GCM xác minh tag & giải mã
    alt Xác thực & giải mã thành công
        Node->>NVS: nvs_config_save(): Lưu SSID, Pass, Gateway IP, NodeID, RoomID, AuthKey
        Node->>Node: pairing_fsm_complete() → Xóa OOB khỏi RAM
        Node-->>Mesh: OP_STATUS = 0 (SUCCESS)
        Mesh-->>GW: Xác nhận thành công
        GW-->>UI: Toast "Ghép nối thành công thiết bị!"
        Node->>Node: vTaskDelay(1500ms) → esp_restart()
        Node->>Node: Boot lại → Wi-Fi STA → SNTP → Ingest Authenticator Telemetry
    else Tag không khớp / Dữ liệu bị giả mạo
        Node-->>Mesh: Bỏ qua bản tin (Reject fail-closed)
    end
```


---

### 🌐 Bảng endpoint HTTP giữa Gateway và các node

| Hướng | Endpoint | Payload | File xử lý |
|---|---|---|---|
| Node Env → Gateway | `POST :8080/api/readings` | JSON telemetry + 3 header HMAC | `WifiDataReceiver.kt` |
| Gateway → Node cửa | `POST :80/api/keypad` | `{"cmd":"*000#"}` | `api_keypad_handler` |
| Gateway → Node cửa | `POST :80/api/control` | `{"action":"UNLOCK"}` | `api_control_handler` |
| Gateway → Node cửa | `GET :80/api/credentials` | — | `api_credentials_get_handler` |
| Gateway → Node cửa | `POST :80/api/credentials/delete` | `{"type","index","id","pin"}` | `api_credentials_delete_handler` |

---

### 🧪 Các bước kiểm chứng trên phần cứng thật

```bash
# 1. Theo dõi node môi trường ký và gửi telemetry
~/.platformio/penv/bin/pio device monitor -e esp32-s3-devkitc-1 \
  -d node_sensor_enviroment | grep -E "sensors:|Telemetry|INGEST_AUTH"

# 2. Theo dõi node cửa nhận lệnh và đóng/mở relay
~/.platformio/penv/bin/pio device monitor -e esp32-s3-devkitc-1 \
  -d node_rfid_finger_print | grep -E "Virtual Keypad|relay|ACCESS_STATUS"

# 3. Xem Gateway xác thực HMAC và đồng bộ Firebase
adb -s 192.168.16.122:39801 logcat -c
adb -s 192.168.16.122:39801 logcat | grep -E "IngestAuth|WifiDataReceiver|FirebaseSync"

# 4. Kiểm tra nút "Làm mới danh sách" không còn crash
adb -s 192.168.16.122:39801 logcat | grep -E "AndroidRuntime|SmartHomeController"
# Kỳ vọng: không còn "Can't toast on a thread that has not called Looper.prepare()"
```

---

## 🔒 Security Architecture & Privacy Guarantee

1. **Zero Biometrics in Cloud:** Raw fingerprint minutiae templates and face embeddings never leave the local device. The gateway stores encrypted feature vectors in local SQLite databases protected by the Android Keystore.
2. **Cryptographically Signed Face Assertions:** When the Gateway recognizes an enrolled user, it signs a challenge using **ECDSA P-256** with its private hardware key. The Access Node verifies this signature before opening the physical door strike.
3. **HMAC Hardware Salt:** Device identifiers and access logs use an HMAC salt generated per home (`homeSecret`) stored in Keystore-backed storage.

---

## 📄 License & Attribution

- **Source Code:** Distributed under the [Apache License 2.0](LICENSE).
- **ONNX Models:** YuNet (BSD 3-Clause), MobileFaceNet & MiniFASNet (MIT / Open-Source research licenses).
- **Author:** Nguyen Huy (`@nguyenhuy0426`) - *Smart Home Embedded & Edge AI System*.
