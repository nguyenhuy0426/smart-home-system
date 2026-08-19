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

### 1. Access Control Node (`node_rfid_finger_print`)
| Peripheral Component | ESP32-S3 Pin | Protocol / Details |
| :--- | :--- | :--- |
| **MFRC522 RFID Reader** | MOSI: `GPIO 23`<br>MISO: `GPIO 19`<br>SCK: `GPIO 18`<br>SDA/CS: `GPIO 5`<br>RST: `GPIO 27` | SPI (3.3V Logic) |
| **TZM1026 Fingerprint Module** | TX: `GPIO 17`<br>RX: `GPIO 16` | UART (57600 baud, 3.3V) |
| **MPR121 Capacitive Keypad** | SDA: `GPIO 21`<br>SCL: `GPIO 22`<br>IRQ: `GPIO 33` | I2C (Address `0x5A`) |
| **SSD1306 0.96" OLED** | SDA: `GPIO 21`<br>SCL: `GPIO 22` | Shared I2C (Address `0x3C`) |
| **Relay Module (Door Strike)** | Control: `GPIO 26` | Active LOW / Optical Isolation |
| **Buzzer & Status LEDs** | Green LED: `GPIO 2`<br>Red LED: `GPIO 4`<br>Buzzer: `GPIO 15` | Digital Outputs |

### 2. Environment Sensor Node (`node_sensor_enviroment`)
| Peripheral Component | ESP32-S3 Pin | Protocol / Details |
| :--- | :--- | :--- |
| **CJMCU-680 / BME680** | SDA: `GPIO 21`<br>SCL: `GPIO 22` | I2C (Address `0x77` or `0x76`) |
| **DHT22 Sensor** | Data: `GPIO 4` | 1-Wire (10kΩ pull-up resistor) |
| **MQ-7 (Carbon Monoxide)** | Analog OUT: `GPIO 34`<br>Heater PWM: `GPIO 18` | ADC1 Channel 6 (5V High / 1.4V Low Cycle) |
| **GP2Y1014AU0F (Dust PM2.5)** | Analog OUT: `GPIO 35`<br>LED Drive: `GPIO 19` | ADC1 Channel 7 (0.32ms optical pulse) |
| **ST7789 240x240 IPS LCD** | MOSI: `GPIO 23`<br>SCLK: `GPIO 18`<br>CS: `GPIO 14`<br>DC: `GPIO 12`<br>RST: `GPIO 13`<br>BL: `GPIO 32` | High-speed SPI (40MHz) |

---

## 🚀 Build, Flash & Deployment Guide

### A. ESP32 Peripheral Nodes (ESP-IDF / PlatformIO)

Ensure you have **ESP-IDF v5.x** or **PlatformIO** installed:

```bash
# 1. Build and flash the Access Control Node
cd node_rfid_finger_print
pio run -e esp32-s3-devkitc-1 -t upload

# 2. Build and flash the Environment Sensor Node
cd ../node_sensor_enviroment
pio run -e esp32-s3-devkitc-1 -t upload

# Monitor serial output:
pio device monitor -b 115200
```

---

### B. Gateway System App (AOSP Android 15 on Raspberry Pi 4)

#### Step 1: Sync Source Code to AOSP Tree
```bash
rsync -av --exclude='.git' --exclude='out' --exclude='.gradle'   /home/huynn/smart_home/SmartHomeSystem/   /home/huynn/aosp/source/packages/apps/SmartHomeSystem/
```

#### Step 2: Compile with Soong Build System
```bash
cd /home/huynn/aosp/source
systemd-run --user --scope -p ManagedOOMMemoryPressure=auto -p ManagedOOMSwap=auto   bash scripts/build_smarthome.sh SmartHomeSystem
```

#### Step 3: Deploy Over Wi-Fi to Raspberry Pi 4
Connect your development machine and Raspberry Pi 4 to the same local network:
```bash
cd /home/huynn/aosp/source
bash scripts/install_smarthome.sh 192.168.16.122
```

#### Step 4: Verify Live Status & Capture Screenshot
```bash
# View Real-time AI Face Recognition & Camera Logs:
adb -s 192.168.16.122:39801 logcat -d | grep -E "FacePipeline|CameraAccess|YuNet" | tail -n 30

# Capture live screen on Raspberry Pi 4:
adb -s 192.168.16.122:39801 exec-out screencap -p > /tmp/rpi4_live_screen.png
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
