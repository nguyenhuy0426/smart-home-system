# Smart Home System

A local-first smart home built from ESP32 nodes, a Raspberry Pi 4 gateway running Android 15 (AOSP) and an Android app.
The nodes measure the environment, control a door lock and stream camera pictures. The gateway sets up the nodes over
Bluetooth Mesh, shows a tablet dashboard, runs face detection on the device and synchronizes with Firebase.

Main ideas:

- **Works without the Internet.** The door node decides on its own whether to unlock; the sensor node keeps showing
  values on its display when Wi-Fi is down.
- **Fails closed.** On a start-up error the lock relay stays off, an unknown message is rejected, and an uncalibrated
  sensor reports "no value" instead of a guess.
- **Biometrics stay local.** Fingerprint templates stay in the sensor module and face embeddings stay on the gateway.

[Architecture](#architecture) · [Components](#components) · [Hardware](#hardware) · [Security](#security-design) ·
[Set up](#set-up) · [Tests](#tests) · [Status](#status-and-known-limits) · [Documentation](#documentation)

## Architecture

```mermaid
flowchart LR
  subgraph Nodes["ESP32 nodes"]
    ENV["Environment node<br/>ESP32-S3"]
    ACC["Access node<br/>ESP32-S3"]
    CAM["Camera node<br/>ESP32-CAM"]
  end
  subgraph GW["Raspberry Pi 4 gateway, AOSP Android 15"]
    MESH["Bluetooth Mesh<br/>provisioner and proxy"]
    HTTP["HTTP server :8080<br/>HMAC check"]
    FACE["Face pipeline<br/>ONNX Runtime"]
    SVC["Gateway service<br/>rooms, events, queue"]
    UI["Compose dashboard"]
  end
  subgraph FB["Firebase"]
    RTDB[("Realtime Database")]
    AUTH["Authentication"]
    FN["Cloud Function<br/>push notifications"]
  end
  APP["Android app"]

  ENV <-- "Bluetooth Mesh" --> MESH
  ACC <-- "Bluetooth Mesh" --> MESH
  ENV -- "signed HTTP readings" --> HTTP
  SVC -- "HTTP commands on the LAN" --> ACC
  CAM -- "RTSP / RTP JPEG" --> SVC
  MESH <--> SVC
  HTTP --> SVC
  FACE --> SVC
  SVC <--> UI
  SVC <--> RTDB
  RTDB --> FN --> APP
  APP <--> RTDB
  APP --- AUTH
```

Step-by-step sequence diagrams (telemetry, unlocking, commands, face challenge, QR provisioning) are in
[docs/SEQUENCE_DIAGRAMS.vi.md](docs/SEQUENCE_DIAGRAMS.vi.md) (Vietnamese).

## Components

| Folder | What it is | Built with |
|---|---|---|
| [`SmartHomeSystem/`](SmartHomeSystem/) | Gateway: a privileged system app with dashboard, mesh provisioner, HTTP server, face pipeline, person/fall detection model and Firebase sync | Kotlin, Java, Jetpack Compose, ONNX Runtime, Nordic Mesh 3.4.0, Soong |
| [`node_sensor_enviroment/`](node_sensor_enviroment/) | Environment node: temperature, humidity, pressure, gas, CO, dust, colour display | C, ESP-IDF 5.3.2, PlatformIO |
| [`node_rfid_finger_print/`](node_rfid_finger_print/) | Access node: RFID, fingerprint, PIN keypad, OLED, lock relay | C, ESP-IDF 5.3.2, PlatformIO |
| [`node_camera/`](node_camera/) | Camera node: JPEG snapshots and RTSP/RTP stream | C, ESP-IDF 5.3.2, PlatformIO |
| [`smart_home_mobile_app/`](smart_home_mobile_app/) | Phone app: rooms, readings, access history, commands, invitations | Java, Android SDK 24+, Firebase |
| [`functions/`](functions/) | Cloud Function that sends push notifications for door, fall and alarm events | Node.js, Firebase Functions v2 |
| [`secure-face-access-3ddfa/`](secure-face-access-3ddfa/) | Laptop toolkit for face-recognition experiments, enrolment and threshold calibration | Python, ONNX |
| `database.rules.json`, `firestore.rules` | Access rules: everything is denied unless a rule allows it | Firebase |
| [`tests/firebase_rules/`](tests/firebase_rules/) | Tests of the Realtime Database rules in the Firebase emulator | Node.js |
| [`docs/`](docs/) | Architecture, build guide, provisioning guide, bring-up notes | |

## Hardware

Pins come from `include/board_pins.h` of each node, which is the source of truth.

### Access node (ESP32-S3-DevKitC-1)

| Part | Pins | Notes |
|---|---|---|
| MFRC522 RFID reader | CS 10, MOSI 11, SCK 12, MISO 13, RST 14 | SPI2, 3.3 V |
| TZM1026 fingerprint module | ESP TX 16, ESP RX 15, touch 17 | UART1, 115200 baud |
| MPR121 keypad | SDA 8, SCL 9 | I²C `0x5A`, 25 kHz |
| SSD1306 OLED, 128 × 64 | SDA 8, SCL 9 | I²C `0x3C`, also tries `0x3D` |
| Lock relay | 4 | Off at start-up and on error |
| BOOT button | 0 | Hold 3 s: enrol a card; hold 5 s: pairing QR code |
| Fingerprint enrolment button | 5 | Active high, needs a pull-down |

### Environment node (ESP32-S3-DevKitC-1)

| Part | Pins | Notes |
|---|---|---|
| BME680 | SDA 8, SCL 9 | I²C `0x76` or `0x77` |
| MQ-7 carbon monoxide | AO 20 | ADC2 channel 9. GPIO20 is also USB D+, so the board's native USB port must stay unused. The module runs on 5 V: measure AO and add a divider if it can exceed the ADC range |
| GP2Y10 dust sensor | LED 4, Vo 5 | ADC1 channel 4. Reading is locked until the 5 V output has been measured and confirmed safe |
| ST7789 display, 240 × 240 | MOSI 11, SCLK 12, DC 13, RST 14, backlight 15 | SPI2 mode 3, module without CS |
| BOOT button | 0 | Hold 5 s: pairing QR code |

### Camera node (AI-Thinker ESP32-CAM, OV2640)

Standard AI-Thinker pin map with a microSD slot. VGA JPEG with two frame buffers in PSRAM, or one QVGA buffer without
PSRAM.

### Gateway

Raspberry Pi 4 Model B, CSI camera (OV5647) and a touch display, running AOSP Android 15 for Raspberry Pi.

## Interfaces

| Direction | Interface | Purpose |
|---|---|---|
| Environment node → gateway | `POST :8080/api/readings` | Sensor values, signed with HMAC-SHA256 |
| Gateway → access node | `POST /api/keypad`, `POST /api/control` | Commands such as unlock or start enrolment |
| Gateway → access node | `GET /api/credentials`, `POST /api/credentials/delete` | List and remove cards and fingerprints; removal needs a PIN |
| Client → camera node | `GET /api/snapshot`, RTSP | JPEG picture and stream; both need the node's key |
| Gateway ↔ nodes | Bluetooth Mesh vendor model | Provisioning, status, keypad commands, face challenge and assertion |

Commands of the access node, from the keypad or the dashboard:

| Command | Action |
|---|---|
| `*000#` | Enrol an RFID card (30 s window) |
| `*001#` | Enrol a fingerprint |
| `*002#` | Allow face enrolment on the gateway |
| `*003#`, `*004#`, `*006#` | Change the door, master or one-time guest PIN |
| `*005#` | Delete a card or fingerprint |
| `*007#` | Turn the additional door PIN on or off |
| `*008#` | Health check |
| `*009#` | Emergency lock: relay off |
| `*010#` | Show the pairing QR code |

## Security design

| Topic | Implementation |
|---|---|
| Wi-Fi setup | The node shows a QR code with a random 16-byte secret. The gateway derives a key from it (HKDF-SHA256) and sends the Wi-Fi settings encrypted with AES-256-GCM, so the password never travels in clear text |
| Sensor messages | HMAC-SHA256 with timestamp and nonce; the gateway refuses old and repeated messages |
| Cards and PINs | Card numbers are stored as HMAC values; PINs use PBKDF2 with a salt per slot and growing lock-out times |
| Face unlock | The gateway signs a one-time challenge with ECDSA P-256; the access node verifies it before switching the relay |
| Secrets | None in the source. Nodes read them from NVS, the gateway from `/data/secure/`, the mobile app from `local.properties` |
| Cloud data | Database rules deny by default and separate the homes from each other |

Never commit `.env`, `local.properties`, `google-services.json`, service-account files, keystores or
`smarthome_oauth_secrets.json`; `.gitignore` covers them. See [CONFIG_REQUIRED.md](CONFIG_REQUIRED.md) for every value the
system needs and where to put it.

## Set up

### 1. Configuration

Create a Firebase project and fill in the values listed in [CONFIG_REQUIRED.md](CONFIG_REQUIRED.md) and
[smart_home_mobile_app/FIREBASE_SETUP.md](smart_home_mobile_app/FIREBASE_SETUP.md). Deploy the rules before you connect
any device:

```bash
npx firebase-tools deploy --only database --project <firebase-project-id>
```

### 2. ESP32 nodes

Install [PlatformIO](https://platformio.org/). Run in the folder of each node:

```bash
pio run                                                          # build
ls -l /dev/serial/by-id/                                         # find the board
pio run -t upload --upload-port /dev/serial/by-id/<board-id>     # flash
pio device monitor -b 115200 --port /dev/serial/by-id/<board-id>
```

Use the `/dev/serial/by-id/` name. The two ESP32-S3 boards swap `ttyACM0` and `ttyACM1` between restarts, and flashing the
wrong one gives no error. Keep the upload-offset scripts in `platformio.ini`; without them the board keeps running its old
firmware.

### 3. Gateway

`SmartHomeSystem` is a platform-signed system app and is built inside an AOSP tree for the Raspberry Pi 4:

```bash
rsync -av --exclude='.git' --exclude='out' --exclude='.gradle' SmartHomeSystem/ "$AOSP/packages/apps/SmartHomeSystem/"
cd "$AOSP"
source build/envsetup.sh
lunch aosp_rpi4-bp1a-userdebug        # must match the release of the installed image
ALLOW_MISSING_DEPENDENCIES=true m SmartHomeSystem
```

`deploy_aosp.sh <gateway-ip>:<adb-port>` installs the result; set the paths at the top of the script to your tree first.
Details and pitfalls: [docs/BUILD_AND_FLASH_GUIDE.md](docs/BUILD_AND_FLASH_GUIDE.md) and
[docs/BRING_UP_NOTES.md](docs/BRING_UP_NOTES.md).

### 4. Mobile app

```bash
cd smart_home_mobile_app
echo "FIREBASE_API_KEY=<your key>" >> local.properties       # ignored by Git
./gradlew assembleDebug
```

### 5. Pair a node

1. Hold BOOT for 5 s (or enter `*010#`). The node shows a QR code for 120 s.
2. On the gateway, open the room, choose to add a device and scan the code.
3. Enter the Wi-Fi name and password. The node stores them and restarts.

More: [docs/QR_PROVISIONING_GUIDE.md](docs/QR_PROVISIONING_GUIDE.md).

## Tests

```bash
./test_all.sh                  # firmware logic of the three nodes, then the database rules
SKIP_RULES=1 ./test_all.sh     # firmware logic only: needs CMake and a C compiler
```

| Suite | Result | Date |
|---|---|---|
| Access node, host tests | 17 of 17 passed | 2026-12-23 |
| Environment node, host tests | 9 of 9 passed | 2026-12-23 |
| Camera node, host tests | 1 of 1 passed | 2026-12-23 |
| Gateway unit tests (need the AOSP tree) | 103 of 103 passed | 2026-08-26 |
| Mobile app, `./gradlew testDebugUnitTest` | 7 of 7 passed | 2026-07-04 |

The first three run on a PC without a board; they check protocol, storage and state-machine code, not the hardware. The
gateway and mobile suites have grown since then (112 and 55 test methods in the source) and were not run again for this
table.

## Status and known limits

Bench results are from 26 August 2026 unless noted; the full record is in
[docs/BRING_UP_NOTES.md](docs/BRING_UP_NOTES.md).

| Part | State |
|---|---|
| Both ESP32-S3 nodes | Build, flash and show a pairing QR code; the gateway finds both |
| RFID, fingerprint, OLED, relay | Detected and used on the bench |
| BME680 | Temperature, humidity and gas valid; the pressure of this module is out of range and is withheld |
| MPR121 keypad | Not detected in that bench run; without it the node takes the same commands from the gateway |
| MQ-7 (CO) | Not calibrated, so no CO value is published. **Not a safety alarm** |
| Dust sensor | Locked until its output voltage is confirmed safe for the ESP32 |
| Camera node | Protocol code tested on a PC; no end-to-end video trial is recorded here |
| Face unlock | **Disabled** (`face_unlock_enabled: false` in the [model manifest](SmartHomeSystem/models/face/MODEL_MANIFEST.json)) until recognition thresholds and spoof detection are calibrated on the gateway. Detection and enrolment code is present |

- The enrolment button on GPIO5 of the access node starts fingerprint enrolment without a message on the display or the
  gateway. Keep it inside the enclosure.
- HTTP between the gateway and the nodes is not encrypted. Use a separate, trusted Wi-Fi network.
- This is a student prototype. Do not use it as the only lock or as a gas alarm.

## Documentation

| Document | Contents |
|---|---|
| [CONFIG_REQUIRED.md](CONFIG_REQUIRED.md) | Every setting and secret, and where it belongs |
| [docs/ARCHITECTURE.md](docs/ARCHITECTURE.md) | Architecture and data formats (early design; some choices changed later) |
| [docs/BUILD_AND_FLASH_GUIDE.md](docs/BUILD_AND_FLASH_GUIDE.md) | Build and flash manual (Vietnamese) |
| [docs/QR_PROVISIONING_GUIDE.md](docs/QR_PROVISIONING_GUIDE.md) | QR pairing |
| [docs/BLE_MESH_PHASES.md](docs/BLE_MESH_PHASES.md) | Bluetooth Mesh protocol and rollout |
| [docs/BRING_UP_NOTES.md](docs/BRING_UP_NOTES.md) | Bench record and the faults found, with their causes |
| [docs/SEQUENCE_DIAGRAMS.vi.md](docs/SEQUENCE_DIAGRAMS.vi.md) | Sequence diagrams (Vietnamese) |
| [docs/HANDOFF.md](docs/HANDOFF.md) | Development state in August 2026 (Vietnamese) |

## Authors and licenses

Developed by Nguyen Nhat Huy with teammates; some branches were contributed by other team members.

There is no license file for the project's own code yet, so all rights are reserved by the authors. Third-party parts keep
their own licenses: the face models list theirs in the [model manifest](SmartHomeSystem/models/face/MODEL_MANIFEST.json),
and `secure-face-access-3ddfa/` has its own [license](secure-face-access-3ddfa/LICENSE) and
[notices](secure-face-access-3ddfa/THIRD_PARTY_NOTICES.md).
