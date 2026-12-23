# AGENTS.md — Smart Home System

Tài liệu định hướng cho agent/kỹ sư mới. Chi tiết sâu hơn: `README.md` (tổng quan, trạng thái),
`docs/BRING_UP_NOTES.md` (trạng thái phần cứng chi tiết, mục *Gateway unit tests*), `docs/ARCHITECTURE.md`,
`docs/BUILD_AND_FLASH_GUIDE.md`, `docs/QR_PROVISIONING_GUIDE.md`, `docs/HANDOFF.md`.
Trạng thái hiện tại của từng phần: xem `README.md` và `docs/HANDOFF.md` (không ghi ở đây vì nhanh lỗi thời).

---

## 1. Hệ thống

Nhà thông minh 3 tầng, AI chạy tại biên:

| Tầng | Thành phần | Vai trò |
|---|---|---|
| **Nodes** | 2× ESP32-S3 (`node_rfid_finger_print`, `node_sensor_enviroment`) + `node_camera` (ESP32-CAM, OV2640) | Cảm biến, kiểm soát cửa (RFID/vân tay/PIN/relay), stream RTSP |
| **Gateway** | Raspberry Pi 4 chạy AOSP Android 15, app `SmartHomeSystem` (priv-app, ký `platform`) | Provisioner BLE Mesh, nhận telemetry, Edge AI (YuNet→ArcFace→MiniFASNet), HTTP `:8080`, UI tablet Compose, đồng bộ Firebase |
| **Cloud** | Firebase (Firestore + Realtime DB + Auth + Storage), `functions/`, mobile app Java | Đồng bộ, xác thực, xem từ xa |

Các nguyên tắc thiết kế (phá vỡ chúng là lỗi bảo mật/an toàn, không phải lựa chọn style):
- **Local-first:** node tự mở cửa khi mất mạng; màn hình node luôn hiển thị.
- **Fail-closed:** lỗi khởi tạo → relay OFF; gói lạ → reject. Cảm biến chưa calibration xuất `nan`/`disarmed` là đúng thiết kế.
- **Không có biometrics trên cloud:** template vân tay và face embedding không rời thiết bị; node không bao giờ nhận embedding.
- **Không gửi Wi-Fi plaintext qua BLE:** provisioning dùng QR + HKDF-SHA256 + AES-256-GCM.
- **Mọi HTTP đều ký HMAC-SHA256** (header Timestamp/Nonce/Signature, lệch đồng hồ ≤300 s + cache nonce).
- **Secrets đọc lúc chạy**, không nằm trong source: NVS trên node, `/data/secure/` + Android Keystore trên gateway.

---

## 2. Bản đồ repository

```
smart_home/
├── SmartHomeSystem/            # Gateway AOSP (Kotlin + Java), build bằng Soong (Android.bp)
│   ├── src/com/android/smarthome/
│   │   ├── gateway/            # SmartHomeGatewayService (orchestrator), WifiDataReceiver (:8080), IngestAuthenticator (HMAC)
│   │   ├── gateway/ui/         # Compose: SmartHomeApp.kt, SmartHomeController.kt (state), SettingsScreen, AnalyticsScreen
│   │   ├── mesh/               # NordicMeshController (provisioner), BleMeshService, MeshVendorCodec.java, QrProvisioningCoordinator, MeshConfigSealer
│   │   ├── face/               # FacePipelineController, YuNetDetector, ArcFaceRecognizer, MiniFasNetPadEngine, FaceCredentialRepository
│   │   ├── camera/             # CameraAccessController (Camera2 + watchdog), QrCodeScanner, QrPairingCodec
│   │   ├── video/              # RtspFrameReceiver, Rfc2435JpegDepacketizer, OnnxInferenceService (YOLO person/fall)
│   │   ├── security/           # LoginRegisterActivity, FaceAssertionSigner/Coordinator (ECDSA P-256), OAuthBackendHandler, FirebaseAuthSession
│   │   ├── firebase/           # FirebaseSyncService, FirebaseSyncQueue (durable), JsonPayloadComparator
│   │   ├── data/, repository/  # HomeModels, HomeSnapshotParser, Repositories.kt
│   │   └── ota/                # OtaCoordinator (stub, phase 2)
│   ├── libs/                   # mesh-3.4.0.aar (Nordic), onnxruntime-android.aar, ZXing, SpongyCastle, Gson
│   ├── jni/arm64-v8a/          # libonnxruntime.so, libonnxruntime4j_jni.so
│   ├── models/face/            # yunet, arcface_mnet, minifasnet ONNX + MODEL_MANIFEST.json
│   ├── config/                 # smarthome_oauth_secrets.example.json (mẫu cho /data/secure)
│   └── tests/                  # JVM host tests (java_test_host SmartHomeSystemUnitTests)
├── node_rfid_finger_print/     # ESP32-S3 Access node, "NODE-ACCESS-01" (gateway gửi lệnh mặc định tới unicast 0x0002)
├── node_sensor_enviroment/     # ESP32-S3 Environment node, "NODE-ENV-01"
├── node_camera/                # ESP32-CAM: RTSP/HTTP server, provisioning AP/BLE, SD storage
├── smart_home_mobile_app/      # Android Java app (Gradle), Firebase Auth + Realtime DB
├── functions/                  # Firebase Cloud Functions (Node.js); rules: firestore.rules, database.rules.json
├── secure-face-access-3ddfa/   # Python UniFace + FastAPI — dự án nghiên cứu/attendance, KHÔNG nằm trong luồng gateway
├── docs/                       # ARCHITECTURE, BUILD_AND_FLASH_GUIDE, QR_PROVISIONING_GUIDE, HANDOFF, user_manual/
└── deploy_aosp.sh              # Push APK + odex/vdex qua adb → /system/priv-app/, restart DashboardActivity
```

Mỗi node: `src/`, `include/board_pins.h` (nguồn duy nhất cho sơ đồ chân, có `_Static_assert`), `test/` (host tests CMake/CTest).

---

## 3. Runtime gateway

`SmartHomeGatewayService.kt` (foreground service) điều phối. Trình tự `onCreate()`:
1. `OAuthBackendHandler.loadSecrets()` đọc `/data/secure/smarthome_oauth_secrets.json` (chmod 600, owner là uid của app): `home_id`, `access_node_address` (phải trong 1..0x7FFF), `camera_sources`, `ingest_hmac_secret`.
2. Parse `MODEL_MANIFEST.json`, khởi tạo `FaceCredentialRepository` (cosine threshold + second-best margin).
3. Bind `WifiDataReceiver` (HTTP `:8080`, verify qua `IngestAuthenticator`), `BleMeshService` (Nordic Mesh SDK, scan PB-GATT `0x1827` / Proxy `0x1828`), `FirebaseSyncService`.
4. Khởi tạo `OnnxInferenceService` + `RtspFrameReceiver` cho từng camera đã cấu hình.

UI: `DashboardActivity` → `SmartHomeApp` (Compose) → `SmartHomeController` (state immutable). Callback từ thread pool HTTP phải `mainHandler.post {}` về main looper — đã từng crash `Can't toast on a thread that has not called Looper.prepare()`.

ONNX Runtime: chỉ dùng API có trong `libs/onnxruntime-android.aar` đi kèm (phiên bản cố định theo aar + `.so` trong `jni/`).

Provisioning: `BleMeshService.provisionWithQr()` → `QrProvisioningCoordinator` (timeout 100 s) → `NordicMeshController` (GATT MTU 517, backoff 1–16 s) → provision Static OOB → `ConfigAppKeyAdd` → `ConfigModelAppBind` → `OP_SET_CONFIG` sealed bởi `MeshConfigSealer`.

---

## 4. Giao thức BLE Mesh

- **CID** `0x02E5` · **Model ID** `0x0001` · **Group** `0xC001` (ACCESS_STATUS).
- Opcode (nguồn chân lý: `include/mesh_vendor_opcodes.h`, giống hệt ở 2 node, và `MeshVendorCodec.java` mirror; test `test_mesh_opcodes.c` + `MeshVendorCodecTest`): `0x01 SET_CONFIG` (GW→node, sealed), `0x02 STATUS`, `0x03 KEYPAD_ACT`, `0x04 RELAY_CTRL`, `0x05 KEYPAD_CMD`, `0x06 FACE_CHALLENGE_RESPONSE`, `0x07 FACE_ASSERTION`, `0x08 FACE_ASSERTION_RESULT`, `0x09 FACE_ENROLLMENT`, `0x0A` reserved, `0x0B ACCESS_STATUS` (→ group), `0x0C FACE_CHALLENGE_REQUEST`. `_Static_assert` giữ opcode ≤ `0x3F`.
- Đổi opcode = sửa 3 chỗ: header ở 2 node + `MeshVendorCodec.java`, kèm test.
- ACCESS_STATUS (`access_status_link.h`): 8 byte, không phân mảnh — magic `0xA5`, seq|flags, trạng thái rfid/fpr/kpad, **số chữ số PIN (không bao giờ giá trị)**, event kind, result, uptime saturating, CRC-8/ATM.
- Unicast address hợp lệ `0x0001..0x7FFF`; node từ chối `0x0000`.
- **PB-GATT bắt buộc:** `CONFIG_BLE_MESH_PB_GATT=y` trong `sdkconfig.defaults`; `ble_mesh_handler.c` có `#error` chặn build nếu tắt. Nordic SDK chỉ hỗ trợ PB-GATT/Proxy — tắt đi thì gateway scan không thấy node và cả hai phía đều không log lỗi.
- QR: `SH1:<TYPE>:<NODEID>:<BASE32_OOB>` (TYPE = ACC/ENV), node_id ≤16 ký tự `[A-Z0-9-]` (lowercase/underscore đẩy qrcodegen sang byte mode và tràn), OOB 16 byte → Base32 26 ký tự. `PROV_QR_MAX_LEN` dẫn xuất bằng macro (= 51), không hardcode.

---

## 5. Luồng dữ liệu chính

**Telemetry (mỗi ~1 s):** node ENV sample → `nvs_config_next_sequence()` → render ST7789 → `ingest_auth_sign()` → `POST http://<gw>:8080/api/readings` → `IngestAuthenticator.verify()` → state gateway → `FirebaseSyncQueue` (idempotent theo `nodeId+sequence`). Node ACCESS cũng post cùng endpoint.

**Mở cửa offline:** RFID/vân tay → so `HMAC-SHA256(UID)` với hash trong NVS (không lưu UID gốc) → (tuỳ chọn) PIN PBKDF2-HMAC-SHA256 20 000 vòng, salt riêng từng slot → relay giữ 5 s khi credential còn hiện diện → publish ACCESS_STATUS lên `0xC001`. Sai PIN khoá luỹ tiến 60 s → 900 s.

**Lệnh từ dashboard (dual-path):** gateway gửi song song BLE Mesh `OP_KEYPAD_CMD` và HTTP LAN `POST :80/api/keypad` (HMAC, `http_auth.c`); node dedupe bằng `command_dedupe_accept()`. Bảng lệnh trong `execute_virtual_command` (`main.c`): `*000#` thẻ, `*001#` vân tay, `*002#` mặt, `*003#` PIN cửa, `*004#` PIN master, `*005#` xoá, `*006#` PIN khách 1 lần, `*007#` bật/tắt PIN, `*008#` health, `*009#` khoá khẩn cấp (`relay_force_off()`), `*010#` pairing QR. `*003#/*004#/*006#` cố ý không xử lý ở nhánh virtual (xem comment trong code).

**Mở khoá bằng mặt:** `FacePipelineController`: YuNet → FaceTracker (IoU 0.30, 500 ms) → FaceQualityGate → ArcFace 512-D → cosine match (kho AES-GCM) → MiniFASNet PAD → TemporalConsensus → `FaceAssertionCoordinator` nhận challenge từ node qua mesh → ký ECDSA P-256 bằng Keystore (`FaceAssertionSigner`) → node xác minh chữ ký trước khi cấp relay.

**Cấp Wi-Fi qua QR:** node hiển thị QR (chứa OOB) → gateway quét + nhập SSID/pass → `MeshConfigSealer`: `K_seal = HKDF-SHA256(salt=node_uuid, IKM=oob)`, seal `[0x02][nonce 12B][cipher][tag 16B]` (AAD=node_uuid) → `OP_SET_CONFIG` → node mở seal, lưu NVS, trả `OP_STATUS=0`, reboot sau 1500 ms → Wi-Fi STA → SNTP → telemetry. Buffer bí mật zeroize trên mọi đường thoát. Giới hạn field: ssid 1–32, pass 8–63, gatewayIp 7–15, nodeId/roomId 1–63, authKey 32–64, plaintext ≤255. Các giới hạn này phải khớp giữa firmware và gateway — lệch nhau là pairing thất bại im lặng (đã xảy ra 3 lần).

---

## 6. Build · Flash · Test · Deploy

### Node firmware (PlatformIO, framework ESP-IDF 5.3.2)
```bash
# Host tests, không cần phần cứng (chạy từ thư mục node tương ứng)
rm -rf /tmp/access-t && cmake -S test -B /tmp/access-t && cmake --build /tmp/access-t -j8 && ctest --test-dir /tmp/access-t --output-on-failure   # node_rfid_finger_print
rm -rf /tmp/env-t    && cmake -S test -B /tmp/env-t    && cmake --build /tmp/env-t -j8    && ctest --test-dir /tmp/env-t --output-on-failure      # node_sensor_enviroment
rm -rf /tmp/cam-t    && cmake -S test -B /tmp/cam-t    && cmake --build /tmp/cam-t -j8    && ctest --test-dir /tmp/cam-t --output-on-failure      # node_camera

# Build / flash
~/.platformio/penv/bin/pio run
~/.platformio/penv/bin/pio run -t upload --upload-port /dev/serial/by-id/usb-1a86_USB_Single_Serial_<ACCESS_USB_SERIAL>-if00   # ACCESS
~/.platformio/penv/bin/pio run -t upload --upload-port /dev/serial/by-id/usb-1a86_USB_Single_Serial_<ENV_USB_SERIAL>-if00   # ENV
```
- Flash là thao tác lên phần cứng thật: chỉ làm khi người dùng yêu cầu, và luôn theo USB serial by-id. `/dev/ttyACM0/1` đổi thứ tự giữa các lần cắm; flash nhầm board vẫn boot bình thường nhưng không thấy ngoại vi.
- Nhận diện board qua boot log: ACCESS = `MFRC522: detected version=0x92`; ENV = `BME680_I2C: detected address=0x77`.
- Flash đúng = `Wrote ... at 0x00020000` + `Hash of data verified.`. Builder espressif32 tự chọn `0x210000` (ota_0) trong khi bootloader boot `factory` ở `0x20000` → "flash thành công" nhưng chạy firmware cũ. Hook sửa offset khác nhau theo node — giữ nguyên: ACCESS `scripts/fix_espidf_upload_offset.py`; ENV `board_upload.offset_address = 0x20000` + `fix_app_upload_offset.py`.

### Gateway AOSP
```bash
rsync -av --exclude='.git' --exclude='out' --exclude='.gradle' SmartHomeSystem/ /home/huynn/aosp/source/packages/apps/SmartHomeSystem/
cd /home/huynn/aosp/source && bash scripts/build_smarthome.sh            # = lunch aosp_rpi4-bp1a-userdebug + ALLOW_MISSING_DEPENDENCIES=true m SmartHomeSystem
bash /home/huynn/smart_home/deploy_aosp.sh 192.168.x.122:<port>          # cổng adb đổi mỗi lần reboot
```
- Có hai bản clone: sửa trong `~/smart_home` mà không rsync thì Soong build bản cũ.
- Lunch phải là `aosp_rpi4-bp1a-userdebug` (khớp `ro.build.id` BP1A.250505.005). `trunk_staging` sinh APK khai codename Baklava → PackageManager xoá package sau reboot và mất `/data`.
- Build bằng Soong (`Android.bp`); `app/build.gradle` chỉ để IDE index. Chỉ một tiến trình Soong một lúc (`out/.lock`) — lỗi lock là đang xếp hàng.
- Sau khi sửa manifest: `aapt2 dump permissions <apk> | grep BLUETOOTH_SCAN` phải có `usesPermissionFlags='neverForLocation'`; thiếu cờ thì scan BLE trả 0 kết quả khi tắt location. Comment XML trong manifest không được chứa `--` (aapt2 báo `not well-formed`).
- Deploy và adb lên Pi là thao tác trên thiết bị thật — chỉ làm khi được yêu cầu.

### Gateway unit tests (JVM, không cần thiết bị)
```bash
cd /home/huynn/aosp/source && bash scripts/build_smarthome.sh SmartHomeSystemUnitTests
# rồi chạy JUnitCore với classpath trong README mục "Gateway unit tests"
```
Module là pure JVM: một test tham chiếu `android.*` làm cả module ngừng biên dịch. Tách logic thuần (parse, codec, seal) ra file không phụ thuộc Android (mẫu: `QrPairingCodec.kt`).

### Mobile app
```bash
cd smart_home_mobile_app && ./gradlew assembleDebug
```

---

## 7. Bẫy đã gặp (lý do của các ràng buộc trên)

1. SSID 32 ký tự bị chối vì `wifi_ssid[32]` cần NUL → đã sửa `[33]` + `strlcpy`; `test_config_ssid_length_boundary()` chốt 1..32.
2. QR node-id 15–16 ký tự bị từ chối im lặng do `PROV_QR_MAX_LEN` hardcode 49 < 51.
3. ST7789 không kéo RES → init mất, màn hình trắng dù log báo ready.
4. MQ-7 cần calibration 600 s; GP2Y1010 cần `BOARD_GP2Y1010_ADC_SAFETY_VERIFIED=1` sau khi xác minh mạch chia áp 5 V. Trước đó `nan`/`status=disarmed` là đúng.
5. DHT22 đã gỡ khỏi node ENV; trường `"dht22"` trong JSON chỉ để tương thích schema v1.
6. Pi 4 dùng chung radio BLE/Wi-Fi → kết quả scan thưa, hit đầu tiên mất 8–60 s.

---

## 8. Quy ước code

- **Firmware C:** sơ đồ chân chỉ sửa trong `include/board_pins.h`; lỗi → fail-closed; buffer bí mật → zeroize; log có tiền tố module (`BLE_MESH_HANDLER:`, `DISPLAY_ST7789:`, `ACCESS_I2C:`).
- **Gateway Kotlin/Java:** state qua `SmartHomeController`, callback về main thread; secrets chỉ trong Android Keystore / `/data/secure`; không hardcode danh tính hay quyền quản trị.
- **Schema telemetry:** không đổi nghĩa field có sẵn; thêm field optional thì được, còn lại bump `schemaVersion`.
- **Test:** node có host test CMake/CTest, gateway có JVM test; tính năng mới kèm test (mẫu: `test_prov_seal.c`, `QrPairingCodecTest`).

---

## 9. Chẩn đoán nhanh

```bash
# Serial monitor (ENV: ...060829, ACCESS: ...060942)
~/.platformio/penv/bin/pio device monitor -b 115200 --port /dev/serial/by-id/usb-1a86_USB_Single_Serial_<ENV_USB_SERIAL>-if00
# ENV kỳ vọng: BME680 detected · BLE[ready=yes] TIME[synced=yes] · sensors:... mỗi chu kỳ
# ACCESS kỳ vọng: MFRC522 detected version=0x92 · TZM1026 handshake 0xFE · relay events

adb -s <IP:PORT> logcat -d | grep -E "BleMeshService|NordicMesh|QrProvisioning|IngestAuth|WifiDataReceiver|FacePipeline" | tail -n 50
adb -s <IP:PORT> shell "su 0 dumpsys bluetooth_manager" | grep "Total number of results"
```

---

## 10. Muốn sửa X thì mở file nào

| Muốn sửa | Mở file |
|---|---|
| Lệnh bàn phím | `node_rfid_finger_print/src/main.c` (`execute_virtual_command`) + `SmartHomeController.kt` |
| Chân phần cứng | `node_*/include/board_pins.h` |
| Opcode mesh | `mesh_vendor_opcodes.h` ×2 + `MeshVendorCodec.java` + test |
| QR / seal Wi-Fi | `prov_qr.c`, `prov_seal.c` (node) + `MeshConfigSealer.kt`, `QrProvisioningCoordinator.kt` |
| Pipeline AI mặt | `face/FacePipelineController.kt` + `security/FaceAssertionCoordinator.kt` |
| Giao diện tablet | `gateway/ui/SmartHomeApp.kt`, `SmartHomeController.kt`, `SettingsScreen.kt` |
| Sync cloud | `firebase/FirebaseSyncService.kt`, `FirebaseSyncQueue.java`, `functions/` |
| Mobile app | `smart_home_mobile_app/app/src/main/java/com/example/smart_home_mobile_app/` |
| Camera / RTSP / YOLO | `camera/CameraAccessController.kt`, `video/RtspFrameReceiver.kt`, `video/OnnxInferenceService.kt` |
