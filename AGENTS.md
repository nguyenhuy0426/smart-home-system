# AGENTS.md — Smart Home System Orientation Guide

> **Mục đích:** Tài liệu ngắn gọn, chính xác để một agent (hoặc kỹ sư mới) đọc trước khi
> đụng vào codebase `/home/huynn/smart_home`. Đọc xong file này bạn phải biết:
> hệ thống làm gì, code nằm ở đâu, dữ liệu chảy thế nào, build/flash/test ra sao,
> và những cái bẫy đã tốn nhiều ngày sửa.
>
> Chi tiết sâu hơn: `README.md` (trạng thái phần cứng + hướng dẫn đầy đủ),
> `docs/ARCHITECTURE.md` (spec 3 tầng), `docs/BUILD_AND_FLASH_GUIDE.md` (build/flash).

---

## 1. TL;DR — Hệ thống là gì

Hệ thống nhà thông minh **3 tầng**, privacy-first, AI chạy hoàn toàn tại biên:

| Tầng | Thành phần | Vai trò |
|---|---|---|
| **Nodes (phòng)** | 2× ESP32-S3 (`node_rfid_finger_print`, `node_sensor_enviroment`) + `node_camera` (ESP32-CAM) | Đo cảm biến, kiểm soát cửa (RFID/vân tay/PIN/relay), stream RTSP |
| **Gateway (biên)** | Raspberry Pi 4 chạy **AOSP Android 15**, app `SmartHomeSystem` (priv-app) | Provisioner BLE Mesh, proxy dữ liệu, **Edge AI** (YuNet→ArcFace→MiniFASNet), máy chủ HTTP `:8080`, tablet UI Compose, đồng bộ Firebase |
| **Cloud** | Firebase (Firestore + Realtime DB + Auth + Storage) + Mobile App Java | Đồng bộ, xác thực người dùng, xem từ xa |

**Nguyên tắc bất biến (không được phá vỡ):**
- **Local-first:** node tự mở cửa khi mất mạng; màn hình node luôn hiển thị.
- **Fail-closed:** mọi lỗi khởi tạo → relay OFF; mọi gói lạ → reject.
- **Zero biometrics in cloud:** template vân tay + face embedding không bao giờ rời thiết bị.
- **Zero plaintext Wi-Fi trên sóng BLE:** provisioning qua QR + HKDF-SHA256 + AES-256-GCM.
- **HMAC-SHA256 ở mọi HTTP** (3 header: Timestamp/Nonce/Signature, chống replay 300 s + cache nonce).

---

## 2. Bản đồ repository

```
smart_home/
├── SmartHomeSystem/            # AOSP Gateway app (Kotlin + Java, build bằng Soong/Android.bp)
│   ├── src/com/android/smarthome/
│   │   ├── gateway/            # SmartHomeGatewayService (orchestrator), WifiDataReceiver (:8080), IngestAuthenticator (HMAC)
│   │   ├── gateway/ui/         # Jetpack Compose: SmartHomeApp.kt (2.8k dòng), SmartHomeController.kt (state), Settings/Analytics
│   │   ├── mesh/               # NordicMeshController.kt (provisioner), BleMeshService.kt, MeshVendorCodec.java, QrProvisioningCoordinator.kt, MeshConfigSealer.kt
│   │   ├── face/               # FacePipelineController, YuNetDetector, ArcFaceRecognizer, MiniFasNetPadEngine, FaceCredentialRepository
│   │   ├── camera/             # CameraAccessController (Camera2 + watchdog), QrCodeScanner, QrPairingCodec
│   │   ├── video/              # RtspFrameReceiver, Rfc2435JpegDepacketizer, OnnxInferenceService (YOLO person/fall)
│   │   ├── security/           # LoginRegisterActivity, FaceAssertionSigner (ECDSA P-256), OAuthBackendHandler, FirebaseAuthSession
│   │   ├── firebase/           # FirebaseSyncService, FirebaseSyncQueue (durable), JsonPayloadComparator
│   │   ├── data/               # HomeModels.kt, HomeSnapshotParser
│   │   ├── repository/         # Home/Room/Device/Command repositories
│   │   └── ota/                # OtaCoordinator (stub/phase 2)
│   ├── libs/                   # mesh-3.4.0.aar (Nordic SDK), onnxruntime-android.aar, ZXing, BouncyCastle
│   ├── jni/arm64-v8a/          # libonnxruntime.so
│   ├── models/face/            # yunet, arcface_mnet, minifasnet ONNX + MODEL_MANIFEST.json
│   └── tests/                  # JVM host tests (103 tests, java_test_host)
│
├── node_rfid_finger_print/     # ESP32-S3 Access Control Node — mesh 0x0002, "NODE-ACCESS-01"
│   ├── src/                    # main.c (2.5k dòng, 6 task RTOS), mfrc522, tzm1026, mpr121, pin_store (PBKDF2),
│   │                           # credential_store, relay, ble_mesh_handler, pairing_fsm, prov_qr/prov_seal, wifi_manager, display_ssd1306
│   ├── include/board_pins.h    # NGUỒN DUY NHẤT cho sơ đồ chân (kèm _Static_assert)
│   └── test/                   # Host tests: CMake + CTest (15/15)
│
├── node_sensor_enviroment/     # ESP32-S3 Environment Node — mesh 0x0003, "NODE-ENV-01"
│   ├── src/                    # main.c (613 dòng, 3 task), bme680, mq7, gp2y1010au0f, display_st7789, ble_mesh_handler, prov_*
│   ├── include/board_pins.h
│   └── test/                   # 9/9
│
├── node_camera/                # ESP32-CAM (OV2640) — RTSP server, provisioning AP/BLE, SD storage
│   └── src/                    # camera_*, rtsp/http server, wifi_provisioning, ble_mesh_handler
│
├── smart_home_mobile_app/      # Android Java app (Firebase Auth + Realtime DB), ~90 files, Gradle
├── secure-face-access-3ddfa/   # Python UniFace server (RetinaFace+ArcFace+PAD), FastAPI — dự án nghiên cứu/attendance, KHÔNG nằm trong luồng gateway
├── functions/                  # Firebase Cloud Functions (Node.js)
├── docs/                       # ARCHITECTURE.md, BUILD_AND_FLASH_GUIDE.md, QR_PROVISIONING_GUIDE.md, HANDOFF.md, user_manual/
└── deploy_aosp.sh              # Push APK + odex/vdex qua adb → /system/priv-app/ + restart DashboardActivity
```

---

## 3. Kiến trúc runtime — Gateway

`SmartHomeGatewayService.kt` (foreground service, ~900 dòng) là **bộ não**. Trình tự `onCreate()`:

1. Nạp secrets từ `OAuthBackendHandler.loadSecrets()` (file `/data/secure/smarthome_oauth_secrets.json`, chmod 600): `home_id`, `access_node_address`, `camera_sources`, `ingest_hmac_secret`.
2. Parse `MODEL_MANIFEST.json`, khởi tạo `FaceCredentialRepository` (cosine threshold + second-best margin).
3. Khởi động 3 dịch vụ con (bind):
   - `WifiDataReceiver` — HTTP server `:8080`, nhận telemetry/sự kiện từ node (HMAC-verify qua `IngestAuthenticator`).
   - `BleMeshService` — quản lý Nordic Mesh SDK, scan PB-GATT (`0x1827`) / Proxy (`0x1828`), vendor model CID `0x02E5`.
   - `FirebaseSyncService` — sync có hàng đợi bền vững.
4. Khởi tạo `OnnxInferenceService` (YOLO person/fall) + `RtspFrameReceiver` cho từng camera đã cấu hình.

**Luồng UI:** `DashboardActivity` → `SmartHomeApp` (Compose, tab Home/Rooms/Stats/Camera/Settings/Account) → `SmartHomeController` (state immutable, callback luôn qua `mainHandler.post`). **Bắt buộc:** mọi callback từ thread pool HTTP phải post về main looper — vi phạm gây crash `Can't toast on a thread that has not called Looper.prepare()` (đã từng xảy ra).

**Provisioning:** `BleMeshService.provisionWithQr()` → `QrProvisioningCoordinator` (timeout 100 s) → `NordicMeshController` (GATT MTU 517, state machine STOPPED→…→READY, backoff 1–16 s) → provision Static OOB → `ConfigAppKeyAdd` → `ConfigModelAppBind` → gửi `OP_SET_CONFIG` sealed (bởi `MeshConfigSealer`).

---

## 4. Giao thức BLE Mesh (quan trọng khi sửa mesh)

- **CID:** `0x02E5` · **Model ID:** `0x0001` · **Group broadcast:** `0xC001` (ACCESS_STATUS).
- Opcode: `0x01 SET_CONFIG` (GW→Node), `0x02 STATUS`, `0x03 KEYPAD_ACT`, `0x04 RELAY_CTRL`, `0x05 KEYPAD_CMD`, `0x06 FACE_CHALLENGE_RESPONSE`, `0x07 FACE_ASSERTION`, `0x08 FACE_ASSERTION_RESULT`, `0x09 FACE_ENROLLMENT`, `0x0B ACCESS_STATUS` (node→group), `0x0C FACE_CHALLENGE_REQUEST`. **Nguồn chân lý duy nhất:** `mesh_vendor_opcodes.h` (cả 2 node, giống hệt nhau) và `MeshVendorCodec.java` (phải mirror).
- Gói ACCESS_STATUS: **8 byte, không phân mảnh** — magic `0xA5`, seq(4)|flags(4), trạng thái rfid/fpr/kpad, **số lượng chữ số PIN (không bao giờ giá trị)**, event kind, result, uptime saturating, CRC-8/ATM.
- Unicast address phải trong `0x0001..0x7FFF` — node từ chối `0x0000` (bug "unassigned" đã sửa).
- **PB-GATT bắt buộc:** `CONFIG_BLE_MESH_PB_GATT=y` trong cả 2 sdkconfig. Nordic SDK chỉ hỗ trợ PB-GATT/Proxy. `ble_mesh_handler.c` có `#error` chặn build nếu tắt — **đừng gỡ**.
- Payload QR provisioning: `SH1:<TYPE>:<NODEID>:<BASE32_OOB>` (ACC/ENV), node_id ≤ 16 ký tự `[A-Z0-9-]`, OOB 16 byte → Base32 26 ký tự. `PROV_QR_MAX_LEN` phải tính bằng macro (4+3+1+16+1+26=51), không hardcode.

---

## 5. Các luồng dữ liệu chính (đọc kỹ trước khi sửa)

### 5.1 Telemetry môi trường (mỗi 1000 ms)
`Node ENV: sample → nvs_config_next_sequence() → ST7789 render → ingest_auth_sign() → POST /api/readings` → `WifiDataReceiver` → `IngestAuthenticator.verify()` (clock lệch ≤300 s, nonce chưa dùng, HMAC khớp) → `SmartHomeGatewayService` cập nhật state → `FirebaseSyncQueue` enqueue (idempotent theo `nodeId+sequence`).

### 5.2 Mở cửa tại chỗ (offline hoàn toàn)
RFID/vân tay → `HMAC-SHA256(UID)` so với hash trong NVS (không lưu UID gốc) → (tùy chọn) xác minh PIN PBKDF2 20k vòng → relay hold 5 s khi credential còn hiện diện → publish `ACCESS_STATUS` lên `0xC001`. Sai PIN lũy tiến: khoá 60 s → 900 s.

### 5.3 Lệnh từ Dashboard (dual-path)
Gateway gửi **song song** BLE Mesh (`OP_KEYPAD_CMD 0x05`) + HTTP LAN (`POST :80/api/keypad`). Node dedupe bằng `command_dedupe_accept()` (cùng `*NNN#` trong cửa sổ chống trùng). Bảng lệnh: `*000#` thẻ, `*001#` vân tay, `*002#` mặt, `*003#` PIN cửa, `*004#` PIN master, `*005#` xoá, `*006#` PIN khách (1 lần), `*007#` bật/tắt PIN, `*008#` health, `*009#` khoá khẩn cấp (`relay_force_off()`), `*010#` pairing QR.

### 5.4 Mở khoá bằng khuôn mặt (challenge–response ký số)
`Camera → FacePipelineController`: YuNet detect → FaceTracker (IoU 0.30, 500 ms) → FaceQualityGate (pose ±10–15°, blur, size ≥24) → ArcFace embedding 512-D → cosine match (AES-GCM encrypted keystore) → MiniFASNet PAD (chống ảnh/màn hình) → TemporalConsensus → `FaceAssertionCoordinator` gửi challenge qua mesh → Gateway ký ECDSA P-256 (Keystore) → node xác minh chữ ký **trước khi** cấp relay. Node không bao giờ nhận embedding.

### 5.5 Cấp Wi-Fi qua QR (OP_SET_CONFIG)
Node render QR (chứa OOB) → gateway quét + nhập SSID/pass → `MeshConfigSealer`: `K_seal = HKDF-SHA256(salt=node_uuid, IKM=oob)`, seal `[0x02][nonce 12B][cipher][tag 16B]` (AAD=node_uuid) → gửi `OP_SET_CONFIG` → node mở seal, lưu NVS, báo `OP_STATUS=0`, **reboot sau 1500 ms** → Wi-Fi STA → SNTP → telemetry. Mọi buffer mật bị zeroize trên mọi đường thoát. Giới hạn field: ssid 1–32, pass 8–63, gatewayIp 7–15, nodeId/roomId 1–63, authKey 32–64, plaintext ≤255.

---

## 6. Bảo mật (tóm tắt)

- Face: `FaceAssertionSigner` ECDSA P-256 trong Android Keystore; `FaceCredentialRepository` AES-256-GCM.
- HTTP: HMAC-SHA256 3 header; node API cục bộ cũng HMAC (`http_auth.c`).
- PIN: PBKDF2-HMAC-SHA256 20k vòng, salt riêng slot, khoá lũy tiến.
- Firebase: firestore.rules — member đọc, gateway-service ghi; access commands cần role cao + audit log.
- `homeSecret` (HMAC salt cho hardwareFingerprint): 256-bit, sinh 1 lần, Keystore, không sync plaintext.

---

## 7. Build · Flash · Test · Deploy (lệnh chính xác)

### Node firmware (ESP-IDF 5.3.2 / PlatformIO)
```bash
# Host tests (không cần phần cứng)
cd node_rfid_finger_print && rm -rf /tmp/access-t && cmake -S test -B /tmp/access-t && cmake --build /tmp/access-t -j8 && ctest --test-dir /tmp/access-t --output-on-failure
cd ../node_sensor_enviroment && rm -rf /tmp/env-t && cmake -S test -B /tmp/env-t && cmake --build /tmp/env-t -j8 && ctest --test-dir /tmp/env-t --output-on-failure

# Build + flash — LUÔN dùng USB serial cố định, KHÔNG dùng /dev/ttyACM0/1 (thứ tự không ổn định)
~/.platformio/penv/bin/pio run
~/.platformio/penv/bin/pio run -t upload --upload-port /dev/serial/by-id/usb-1a86_USB_Single_Serial_5B8E060942-if00   # ACCESS
~/.platformio/penv/bin/pio run -t upload --upload-port /dev/serial/by-id/usb-1a86_USB_Single_Serial_5B8E060829-if00   # ENV
```
- Flash thành công = `Wrote ... at 0x00020000` + `Hash of data verified.` (offset do post-script `fix_espidf_upload_offset.py` / `board_upload.offset_address=0x20000` ép về factory — **đừng gỡ hook**).
- Phân biệt board qua boot log: ACCESS = `MFRC522: detected version=0x92`; ENV = `BME680_I2C: detected address=0x77`.

### Gateway AOSP
```bash
rsync -av --exclude='.git' --exclude='out' --exclude='.gradle' SmartHomeSystem/ /home/huynn/aosp/source/packages/apps/SmartHomeSystem/
cd /home/huynn/aosp/source
source build/envsetup.sh
lunch aosp_rpi4-bp1a-userdebug          # PHẢI khớp ro.build.id của máy (BP1A.250505.005); KHÔNG dùng trunk_staging
ALLOW_MISSING_DEPENDENCIES=true m SmartHomeSystem
# Chỉ 1 tiến trình Soong/lúc (out/.lock) — lỗi lock là xếp hàng, không phải lỗi build
bash /home/huynn/smart_home/deploy_aosp.sh 192.168.16.122:<port>   # deploy qua adb (cổng đổi mỗi lần reboot)
```
- App là `priv-app`, build bằng **Soong (`Android.bp`)**; `app/build.gradle` chỉ để IDE index.
- Sửa manifest xong phải kiểm tra: `aapt2 dump permissions <apk> | grep BLUETOOTH_SCAN` → phải có `usesPermissionFlags='neverForLocation'` (thiếu cờ = scan BLE âm thầm trả 0 kết quả khi tắt location).

### Gateway unit tests (JVM, không cần thiết bị)
```bash
cd /home/huynn/aosp/source && bash scripts/build_smarthome.sh SmartHomeSystemUnitTests
# chạy JUnitCore với classpath đầy đủ (xem README mục "Gateway unit tests") — kỳ vọng 103/103
```
> ⚠️ Module là pure JVM: test mà tham chiếu `android.*` sẽ làm **cả module ngừng biên dịch**. Logic thuần (parse, codec, seal) phải tách vào file không phụ thuộc Android (mẫu đã có: `QrPairingCodec.kt`).

### Mobile app
```bash
cd smart_home_mobile_app && ./gradlew assembleDebug   # Java, Firebase Realtime DB
```

---

## 8. Cái bẫy đã tốn ngày sửa (đừng tái phạm)

1. **PB-GATT tắt** → node phát beacon `0x2B` không có service UUID → gateway scan mãi không thấy, log im lặng cả 2 phía. `CONFIG_BLE_MESH_PB_GATT=y` + `#error` guard.
2. **Thiếu `neverForLocation`** trên `BLUETOOTH_SCAN` → Android coi scan là location → location tắt là scan âm thầm 0 kết quả. Manifest phải giữ cờ; đã gỡ cả 2 quyền location (app không dùng).
3. **SSID 32 ký tự bị chối** — `wifi_ssid[32]` cần NUL nên chỉ nhận 31; đã sửa thành `[33]` + `strlcpy` exact. Test `test_config_ssid_length_boundary()` chốt 1..32.
4. **QR node-id 15–16 ký tự bị từ chối im lặng** — `PROV_QR_MAX_LEN` hardcode 49 < 51 thực tế; đã đổi macro dẫn xuất. `is_valid_node_id()` cấm lowercase/underscore vì qrcodegen rơi vào byte mode hết chỗ.
5. **Flash nhầm board** — 2 board cùng enumerate /dev/ttyACM0/1 không ổn định; flash nhầm = boot tốt nhưng không thấy ngoại vi. Luôn flash theo USB serial (`ls -l /dev/serial/by-id/`).
6. **Offset upload sai** — builder espressif32 tự chọn `0x210000` (ota_0) trong khi bootloader boot `factory` 0x20000 → flash "thành công" nhưng chạy firmware cũ. Post-script ép offset; không gỡ.
7. **Lunch combo sai** (`trunk_staging`) → APK khai `Baklava` → PackageManager từ chối sau reboot + **mất /data**. Luôn `aosp_rpi4-bp1a-userdebug`.
8. **Callback thread pool → UI** → crash Toast. Mọi callback của `SmartHomeController` phải `mainHandler.post {}`.
9. **Sửa code mà quên rsync sang AOSP tree** — Soong build bản cũ, debug vô ích.
10. **ST7789 không kéo RES** → init mất hết, màn hình trắng dù log báo ready.
11. **MQ-7 / GP2Y1010 chưa calibration/safety** → xuất `nan`/`status=disarmed` là **hành vi đúng** (fail-closed), không phải bug. Bụi cần `BOARD_GP2Y1010_ADC_SAFETY_VERIFIED=1` sau khi xác minh mạch chia áp 5 V.
12. **DHT22 đã bị gỡ vĩnh viễn** khỏi node ENV — trường `"dht22"` còn trong JSON chỉ để tương thích schema v1, không mang giá trị.
13. XML manifest **cấm `--` trong comment** — aapt2 báo `not well-formed (invalid token)`.

---

## 9. Quy ước code (bắt buộc tuân thủ)

- **C (firmware):** ESP-IDF 5.3.2 + PlatformIO, FreeRTOS tasks; sơ đồ chân chỉ sửa trong `include/board_pins.h` (kèm `_Static_assert`); mọi lỗi → fail-closed; mọi buffer bí mật → zeroize; log tiền tố module (`BLE_MESH_HANDLER:`, `DISPLAY_ST7789:`, `ACCESS_I2C:`).
- **Kotlin/Java (gateway):** Compose UI + `SmartHomeController` state; callback main-thread; secrets chỉ trong Android Keystore; không hardcode secret (trừ master-admin test `removed@example.com` đã cố ý).
- **Opcode mesh:** sửa 1 chỗ phải sửa 3 chỗ — `mesh_vendor_opcodes.h` (node x2) + `MeshVendorCodec.java`; có `_Static_assert` opcode ≤0x3F và test mirror.
- **Schema telemetry:** không đổi nghĩa field có sẵn (breaking) — thêm field optional thì được; không thì bump `schemaVersion`.
- **Test bắt buộc:** node có host test (CMake/CTest), gateway có JVM test — feature mới kèm test mới (xem mẫu `test_prov_seal.c`, `QrPairingCodecTest`).

---

## 10. Khi gặp vấn đề — chẩn đoán nhanh

```bash
# Node ENV
~/.platformio/penv/bin/pio device monitor -b 115200 --port /dev/serial/by-id/usb-1a86_USB_Single_Serial_5B8E060829-if00
# kỳ vọng: BME680 detected · BLE[ready=yes] TIME[synced=yes] · sensors:... mỗi chu kỳ

# Node ACCESS
~/.platformio/penv/bin/pio device monitor -b 115200 --port /dev/serial/by-id/usb-1a86_USB_Single_Serial_5B8E060942-if00
# kỳ vọng: MFRC522 detected version=0x92 · TZM1026 handshake 0xFE · relay events

# Gateway (thay <IP:PORT> bằng adb devices)
adb -s <IP:PORT> logcat -d | grep -E "BleMeshService|NordicMesh|QrProvisioning|IngestAuth|WifiDataReceiver|FacePipeline" | tail -n 50

# Kiểm tra gateway có thấy node chưa
adb -s <IP:PORT> shell "su 0 dumpsys bluetooth_manager" | grep "Total number of results"
# BLE và Wi-Fi trên Pi 4 dùng chung radio → kết quả quét thưa, hit đầu tiên 8–60 s
```

---

## 11. Bản đồ "muốn sửa X thì mở file nào"

| Muốn sửa | Mở file |
|---|---|
| Thêm lệnh bàn phím mới | `node_rfid_finger_print/src/main.c` (execute_virtual_command) + `SmartHomeController.kt` (map lệnh) |
| Đổi chân phần cứng | `node_*/include/board_pins.h` (cả 2 node) |
| Thêm opcode mesh | `mesh_vendor_opcodes.h` ×2 + `MeshVendorCodec.java` + test |
| Sửa cấu hình QR/Wi-Fi seal | `prov_qr.c`, `prov_seal.c` (node) + `MeshConfigSealer.kt`, `QrProvisioningCoordinator.kt` (gateway) |
| Sửa pipeline AI | `SmartHomeSystem/.../face/FacePipelineController.kt` + `FaceAssertionCoordinator.kt` |
| Sửa giao diện tablet | `gateway/ui/SmartHomeApp.kt`, `SmartHomeController.kt`, `SettingsScreen.kt` |
| Sửa sync cloud | `firebase/FirebaseSyncService.kt`, `FirebaseSyncQueue.java`, `functions/` |
| Sửa mobile app | `smart_home_mobile_app/app/src/main/java/com/example/smart_home_mobile_app/` |
| Camera / RTSP / YOLO | `camera/CameraAccessController.kt`, `video/RtspFrameReceiver.kt`, `OnnxInferenceService.kt` |

---

## 12. Trạng thái hiện tại (2026-08-26)

- ✅ Cả 2 node build + flash + host tests pass (15/15, 9/9); QR pairing hoạt động cả 2 node.
- ✅ Gateway JVM tests 103/103; AOSP build OK (APK 60.8 MB); **discovery BLE đã hoạt động** sau fix PB-GATT (`Found BLE node: NODE-ENV-01 [3C:0F:02:D3:F2:4E]` / `NODE-ACCESS-01 [E8:F6:0A:8A:DE:FE]`).
- ✅ Telemetry transport up (BLE ready, SNTP synced, ~84 ms/cycle); ENV publish T/RH/gas thật.
- ⚠️ Chưa hoàn tất: provisioning end-to-end qua tablet camera (cần chạy thử trên bàn thử), MQ-7 cần calibration 600 s, GP2Y1010 chờ verify mạch chia áp, MPR121 vật lý chưa gắn (dùng Virtual Keypad).
- 🔗 Docs: `docs/user_manual/index.html` (web tài liệu kỹ thuật + user manual, có mermaid diagrams).
