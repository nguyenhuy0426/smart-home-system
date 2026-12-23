# Sơ đồ tuần tự của hệ thống

Tài liệu tiếng Việt, tách ra từ [README](../README.md).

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
adb -s 192.168.x.122:39801 logcat -c
adb -s 192.168.x.122:39801 logcat | grep -E "IngestAuth|WifiDataReceiver|FirebaseSync"

# 4. Kiểm tra nút "Làm mới danh sách" không còn crash
adb -s 192.168.x.122:39801 logcat | grep -E "AndroidRuntime|SmartHomeController"
# Kỳ vọng: không còn "Can't toast on a thread that has not called Looper.prepare()"
```

