# PROMPT BÀN GIAO — Ghép nối node ESP32-S3 bằng QR + cấu hình Wi-Fi bảo mật

> **Cách dùng:** Mở một conversation Claude Code mới tại `/home/huynn/smart_home`, dán nguyên
> nội dung file này (hoặc câu lệnh: *"Đọc `/home/huynn/smart_home/docs/PROMPT_QR_WIFI_PROVISIONING.md`
> và thực hiện đúng theo tài liệu đó"*). Tài liệu này là **self-contained** — agent nhận việc
> không cần đọc lại lịch sử hội thoại cũ.

---

## 0. TÓM TẮT NHIỆM VỤ (đọc phần này trước)

Xây dựng luồng: **quét QR trên màn hình node bằng camera của Raspberry Pi 4 → ghép nối node vào
hệ thống → vào Rooms & Zones chọn phòng → chạm node → panel cấu hình Wi-Fi xổ ra → node nhận được
SSID/password.**

**Ràng buộc tối thượng của chủ dự án:** *"tôi không muốn lộ ssid và password của tôi"*.
Mọi quyết định kỹ thuật phải phục vụ ràng buộc này. Nếu có xung đột giữa tiện lợi và ràng buộc
này, **luôn chọn ràng buộc này**.

---

## 1. BỐI CẢNH HỆ THỐNG

### 1.1. Ba codebase

| Thư mục | Vai trò | Ngôn ngữ / Build |
|---|---|---|
| `SmartHomeSystem/` | Gateway app, **chạy trên Raspberry Pi 4 với AOSP Android 15**, priv-app, `certificate: "platform"`, `platform_apis: true` | Kotlin + Java, Jetpack Compose, build bằng **Soong** (`Android.bp`) |
| `node_rfid_finger_print/` | Node kiểm soát cửa. Mesh addr `0x0002`. RC522 RFID + TZM1026 vân tay + MPR121 keypad + Relay + **OLED SSD1306 128×64 mono** | C, ESP-IDF qua **PlatformIO**, target `esp32-s3-devkitc-1` |
| `node_sensor_enviroment/` | Node môi trường. Mesh addr `0x0003`. BME680 + MQ-7 + GP2Y1010AU0F + **TFT ST7789 240×240** | C, ESP-IDF qua PlatformIO, cùng target |

**Điểm mấu chốt thường bị hiểu nhầm:** Raspberry Pi 4 **chính là** gateway chạy AOSP
(`docs/ARCHITECTURE.md:44`, `SmartHomeSystem/src/.../ui/SettingsScreen.kt:96`). Camera cắm vào Pi
là camera của chính app đó. **Không cần** dựng service riêng trên Pi rồi truyền kết quả sang app —
app tự mở camera và tự decode QR trong process của nó.

### 1.2. Hạ tầng đã có, PHẢI tái sử dụng (đừng viết lại)

| Thành phần | Đường dẫn | Ghi chú |
|---|---|---|
| Pipeline camera | `SmartHomeSystem/src/com/android/smarthome/camera/CameraAccessController.kt` | Camera2 API, `HandlerThread("Camera2Pipeline")`, `analysisExecutor`, phát `YuvFrame` ra `frameListener`. **Thêm consumer QR vào đây**, không mở camera thứ hai. |
| Chính sách vòng đời camera | `SmartHomeSystem/src/com/android/smarthome/camera/CameraLifecyclePolicy.java` | Đang phục vụ face-unlock. Cần thêm chế độ ưu tiên tạm thời cho QR để hai luồng không tranh camera. |
| Provisioner BLE Mesh (Android) | `SmartHomeSystem/src/com/android/smarthome/mesh/NordicMeshController.kt` | **Đã có** `provisionNode(deviceAddress)`, callback `onProvisioned`/`onCandidate`/`onConfigured`, `sendVendor(dest, opcode, payload)`. Chỉ cần bổ sung Static OOB. |
| Codec vendor model | `SmartHomeSystem/src/com/android/smarthome/mesh/MeshVendorCodec.java` | `COMPANY_ID = 0x02e5`, `encodeSetConfig(ssid, pass, gatewayIp, nodeId, roomId, authKey)` → payload NUL-delimited. |
| Parser cấu hình (node) | `node_sensor_enviroment/src/provisioning_parser.c` + `include/provisioning_parser.h` | `bool provisioning_parse_config(const uint8_t *msg, size_t len, app_config_t *cfg)`. **Đã hardened rất tốt** (validate UTF-8, chặn control/overlong/surrogate, bounded NUL fields, kiểm `remaining != 0`, allowlist identifier, `inet_aton`). **Tái dùng nguyên, không sửa logic.** |
| Lưu khoá an toàn (Android) | `SmartHomeSystem/src/com/android/smarthome/security/KeystoreHomeSecretProvider.kt` | Android Keystore, `getOrCreateKey(alias)`. Mẫu để lưu Wi-Fi credentials. |
| Framebuffer OLED | `node_rfid_finger_print/src/display_ssd1306.c` | `static uint8_t s_framebuffer[128*64/8]`, hàm `set_pixel(x,y,on)` ở ~dòng 203, `flush_framebuffer()` ở ~dòng 250. Chỉ cần thêm API public vẽ bitmap. |
| Màn hình TFT | `node_sensor_enviroment/include/display_st7789.h` | 240×240, esp_lcd. API hiện tại là high-level (`render_sample`), cần thêm hàm vẽ QR. |
| Host test harness | `node_rfid_finger_print/test/CMakeLists.txt` | CMake + `OpenSSL::Crypto` + assert-based + `-Wall -Wextra -Werror`, đã strip `-DNDEBUG`. **Mẫu chuẩn để thêm suite mới.** |

### 1.3. CodeGraph

`SmartHomeSystem/.codegraph/` **tồn tại** → khi làm việc trong `SmartHomeSystem/`, dùng
`codegraph explore "<câu hỏi>"` / `codegraph node <symbol>` **trước** grep/find.
Hai node ESP32 **không** được index → dùng grep/read bình thường.

---

## 2. TẠI SAO PHẢI LÀM VIỆC NÀY (lỗ hổng hiện tại)

Luồng provisioning hiện tại **đang làm lộ đúng thứ chủ dự án muốn giấu**:

1. `MeshVendorCodec.encodeSetConfig()` nhét **password Wi-Fi dạng plaintext** vào payload mesh.
2. Payload đó chỉ được bảo vệ bằng AppKey **hardcode trong git**:
   `node_*/src/ble_mesh_handler.c` chứa `s_mesh_net_key = {0x11,0x22,...}`,
   `s_mesh_app_key = {0xAA,0xBB,...}`, **giống hệt nhau ở cả hai node**.
   → Ai clone repo + ngồi trong tầm BLE là giải mã được password Wi-Fi.
3. `auto_provision_*_node()` gọi `bt_mesh_provision()` với các key cứng đó, và gọi
   `bt_mesh_rpl_reset(true)` mỗi lần boot → **tắt luôn chống replay** của BLE Mesh.
4. `esp_ble_mesh_proxy_gatt_enable()` phơi mesh ra mọi thiết bị BLE trong tầm.
5. `DashboardActivity.handleProvisionBleNode()` hardcode `ssid = "SmartHome_WiFi"`,
   `pass = "12345678"`, `authKey = "0123456789abcdef..."`, và **luôn** gửi tới
   `destination = 0x0003` bất kể node nào được quét (tham số `address` chỉ đem đi log).
6. `node_sensor_enviroment/src/main.c:428-437` hardcode Wi-Fi thật của nhà:
   `"Minh Chau"` / `"bella2014"`.

Kiến trúc dưới đây **thay thế toàn bộ** cơ chế trên.

---

## 3. NGUYÊN LÝ THIẾT KẾ (hiểu trước khi code)

> **QR không chứa bí mật của người dùng. QR chứa bí mật của *node*.**
> Wi-Fi credentials đi theo chiều ngược lại, đã được mã hoá bằng khoá dẫn xuất từ chính
> bí mật đó. Ai không nhìn thấy màn hình node thì không giải mã được gì.

Đây là mô hình **OOB-authenticated key exchange**. Không phát minh lại — nó chính là thứ
BLE Mesh gọi là **Static OOB Provisioning**.

### 3.1. Hai lớp bảo vệ

**Lớp 1 — Ghép nối & thiết lập tin cậy: BLE Mesh Static OOB Provisioning (chuẩn).**
- BLE Mesh provisioning **vốn đã là** ECDH trên P-256 + AES-CCM. Giá trị Static OOB 16 byte
  chính là thứ chống MITM: kẻ giả mạo không nhìn thấy QR thì không hoàn tất được xác thực.
- Provisioner (gateway) **sinh NetKey/AppKey ngẫu nhiên** và cấp **DevKey riêng cho từng node**.
  → Xoá sạch key hardcode.
- ESP-BLE-MESH hỗ trợ sẵn: `ESP_BLE_MESH_CAP_STATIC_OOB` / `esp_ble_mesh_set_unprovisioned_device_name`,
  `esp_ble_mesh_provisioner_add_unprov_dev`. Phía Android, `NordicMeshController.provisionNode()`
  đã tồn tại, chỉ cần truyền Static OOB vào.

**Lớp 2 — Bọc credentials: AES-256-GCM ở tầng ứng dụng.**
- Lý do cần thêm lớp này: AppKey của mesh **dùng chung cho nhiều node**. Node môi trường
  về nguyên tắc có thể đọc được message gửi cho node cửa. Wi-Fi password không nên nằm trong
  tầm đó.
- Khoá seal dẫn xuất từ chính OOB 16 byte trong QR — thứ **chưa bao giờ đi qua sóng**:

```
K_seal = HKDF-SHA256(
            IKM  = oob_secret            (16 byte, từ QR)
            salt = node_uuid             (16 byte, UUID thiết bị BLE Mesh)
            info = "smarthome-wifi-seal-v1"
            L    = 32 )
```

- Payload của `OP_SET_CONFIG` đổi thành:
  `[1B version=0x02] [12B nonce] [ciphertext] [16B GCM tag]`
- AAD = `node_uuid ‖ session_id`
- **Plaintext sau khi giải mã = đúng định dạng NUL-delimited hiện tại**
  (`ssid\0pass\0gateway_ip\0node_id\0room_id\0auth_key\0`)
  → đưa thẳng vào `provisioning_parse_config()` **không sửa một dòng nào** của parser.

### 3.2. Định dạng QR

```
SH1:<TYPE>:<NODEID>:<BASE32_OOB>
```

- `SH1` — tag phiên bản giao thức.
- `<TYPE>` — `ACC` (node cửa) hoặc `ENV` (node môi trường).
- `<NODEID>` — **chữ HOA, dùng `-` thay `_`**, ví dụ `NODE-ACCESS-01`.
- `<BASE32_OOB>` — RFC 4648 base32 **không padding** của 16 byte ngẫu nhiên (`esp_fill_random`)
  → đúng 26 ký tự.

Ví dụ: `SH1:ACC:NODE-ACCESS-01:JBSWY3DPEHPK3PXPJBSWY3DPEH` — 49 ký tự.

**Tính toán kích thước QR (đã kiểm chứng, đừng đổi bừa):**
Chuỗi chỉ gồm `0-9 A-Z - :` → nằm trọn trong **alphanumeric mode** của QR.
49 ký tự alphanumeric, ECC-M → **version 3 = 29×29 module**.
- SSD1306 128×64: vẽ **2 px/module** = 58×58 px → **vừa khít chiều cao 64 px**. ✅
- ST7789 240×240: 6 px/module = 174×174 px → rất thoải mái. ✅

⚠️ Nếu thêm ký tự thường hoặc ký tự ngoài tập alphanumeric, QR rớt sang byte mode và
**version sẽ vượt quá 29×29 → không vừa OLED nữa**. Giữ nguyên định dạng.

⚠️ **QR phải được vẽ trên màn hình của node, KHÔNG in thành sticker.** Sticker in sẵn = OOB
vĩnh viễn, bóc dán được sang node giả, chụp ảnh một lần là dùng mãi.

### 3.3. Máy trạng thái chế độ ghép nối (trên node)

```
IDLE ──(giữ nút / lệnh *010#)──> PAIRING
  PAIRING:
    - oob = esp_fill_random(16)                    # chỉ ở RAM, KHÔNG ghi NVS
    - node_uuid = UUID BLE Mesh của thiết bị
    - vẽ QR lên màn hình
    - bật unprovisioned beacon với Static OOB = oob
    - hẹn giờ 120_000 ms
  PAIRING ──(provision xong + nhận OP_SET_CONFIG hợp lệ)──> APPLYING
  PAIRING ──(hết 120s / huỷ)──> IDLE  [wipe oob, xoá QR khỏi màn hình]
  APPLYING:
    - unseal → provisioning_parse_config() → nvs_config_save()
    - memset oob về 0, xoá QR
    - trả OP_STATUS (đã seal) rồi vTaskDelay(1500) → esp_restart()
```

### 3.4. Sơ đồ trình tự

```mermaid
sequenceDiagram
    autonumber
    participant U as Người dùng
    participant N as Node ESP32-S3
    participant Cam as Camera RPi4
    participant App as App AOSP
    participant KS as Android Keystore

    U->>N: Giữ nút / gõ *010# → PAIRING (120s)
    N->>N: oob = esp_fill_random(16B), chỉ nằm ở RAM
    N->>N: Vẽ QR "SH1:ACC:NODE-ACCESS-01:<base32>" lên OLED
    N->>N: Bật unprovisioned beacon, Static OOB = oob
    Note over N: QR KHÔNG chứa ssid/password

    U->>Cam: Đưa camera Pi vào QR
    Cam->>App: YuvFrame (qua CameraAccessController)
    App->>App: ZXing decode mặt phẳng Y → TYPE, NODEID, oob
    Note over App: oob nằm trong ByteArray, KHÔNG log, KHÔNG lưu đĩa

    App->>N: BLE Mesh Provisioning (ECDH P-256), auth = Static OOB
    Note over App,N: MITM thất bại: không thấy QR thì không có oob
    App->>App: Sinh NetKey/AppKey ngẫu nhiên + DevKey riêng cho node
    N-->>App: Provisioning complete → onProvisioned(nodeAddress)

    U->>App: Rooms & Zones → chọn phòng → chạm node → panel Wi-Fi
    U->>App: Nhập SSID/password (CharArray, FLAG_SECURE)
    App->>KS: Lưu/đọc credentials qua Keystore
    App->>App: K_seal = HKDF-SHA256(oob, salt=node_uuid, info="smarthome-wifi-seal-v1")
    App->>N: OP_SET_CONFIG = [0x02][nonce 12B][AES-256-GCM ciphertext][tag 16B]
    N->>N: K_seal (cùng công thức) → unseal → provisioning_parse_config()
    N->>N: nvs_config_save(); memset(oob); xoá QR; esp_restart()
    N-->>App: OP_STATUS đã seal
    App->>U: "Đã cấu hình Wi-Fi cho NODE-ACCESS-01"
```

### 3.5. Đối chiếu mối đe doạ

| Kẻ tấn công | Kết quả |
|---|---|
| Chụp ảnh QR | Chỉ được 16 byte hết hạn sau 120s, dùng một lần. Không có Wi-Fi. |
| Sniff toàn bộ sóng BLE | Chỉ thấy ciphertext hai lớp. Không có oob → không có `K_seal`. |
| Dựng ESP32 giả mạo node | Không hoàn tất được Static OOB authentication → provisioning fail. |
| Node khác trong cùng mesh | Có AppKey nhưng **không có oob** → không mở được lớp GCM. |
| Replay toàn bộ phiên | oob dùng một lần, cửa sổ 120s, nonce GCM duy nhất. Hỏng. |
| `esptool read_flash` node | Chỉ thấy Wi-Fi password của **node đó** (khắc phục bằng Flash Encryption, xem §9). oob **không bao giờ được ghi vào NVS**. |

---

## 4. PHẠM VI CÔNG VIỆC

### 4.1. Trong phạm vi

- Firmware cả hai node: chế độ pairing, sinh OOB, vẽ QR, Static OOB provisioning, unseal GCM.
- Port `provisioning_parser.c` sang node cửa (**hiện chỉ tồn tại ở node môi trường**).
- Xoá `auto_provision_*_node()` và toàn bộ key hardcode.
- App AOSP: QR scanner (ZXing), Static OOB provisioning, seal GCM, panel Wi-Fi trong Rooms & Zones.
- Host test cho toàn bộ phần crypto và parsing.

### 4.2. NGOÀI phạm vi (không tự ý làm)

- Không sửa các lỗi bảo mật khác đã ghi nhận (backdoor PIN `1234`, HTTP không xác thực,
  heap overflow ở `/api/credentials`, `certificates src="user"`...). Chúng nằm ở một
  báo cáo audit riêng và sẽ được xử lý ở đợt khác. **Nếu vô tình chạm vào code đó thì báo,
  đừng tự sửa kèm.**
- Không commit, không push, không tạo PR trừ khi chủ dự án yêu cầu rõ.
- Không đổi giao diện các màn hình ngoài Rooms & Zones.

---

## 5. KẾ HOẠCH TRIỂN KHAI THEO PHASE

> Mỗi phase là một đơn vị hoàn chỉnh: **test đỏ → code → test xanh → refactor → verify**.
> Không sang phase sau khi phase trước chưa xanh.

### PHASE 0 — Việc phải làm trước (không code)

- [ ] Báo chủ dự án: **đổi mật khẩu Wi-Fi `Minh Chau`/`bella2014` ngay**, vì nó đã nằm trong
      git history (`node_sensor_enviroment/src/main.c:428-437`). Kiến trúc mới không cứu được
      secret đã lộ.
- [ ] Xoá hardcoded credentials khỏi source, thay bằng **fail-closed**: chưa provisioned thì
      node không kết nối Wi-Fi, không gửi telemetry, và hiển thị "Chưa cấu hình" trên màn hình.
- [ ] Chạy toàn bộ host test hiện có để có **baseline xanh** trước khi động vào bất cứ thứ gì:
      ```sh
      cmake -S node_rfid_finger_print/test -B /tmp/acc-tests && cmake --build /tmp/acc-tests \
        && ctest --test-dir /tmp/acc-tests --output-on-failure
      cmake -S node_sensor_enviroment/test -B /tmp/env-tests && cmake --build /tmp/env-tests \
        && ctest --test-dir /tmp/env-tests --output-on-failure
      ```

### PHASE 1 — Crypto core + QR payload (thuần host test, KHÔNG cần phần cứng)

Tạo module dùng chung, đặt ở cả hai node (hoặc một thư mục `shared/` rồi include từ hai
`platformio.ini`):

- `prov_seal.c/.h` — `prov_seal_derive_key()`, `prov_seal_open()`, `prov_seal_create()`
  (mbedTLS: `mbedtls_hkdf`, `mbedtls_gcm`).
- `prov_qr.c/.h` — `prov_qr_format()` (tạo chuỗi QR), `prov_qr_parse()` (dùng ở test),
  `base32_encode()` / `base32_decode()` (RFC 4648, không padding).

**Test suite mới** `test/test_prov_seal.c` theo đúng khuôn `test_command_dedupe.c`.
Dùng `OpenSSL::Crypto` làm **cross-check độc lập**: seal bằng OpenSSL, unseal bằng mbedTLS
và ngược lại — nếu hai thư viện đồng ý thì công thức HKDF/GCM là đúng.

Ca kiểm thử bắt buộc:
- [ ] Vector HKDF-SHA256 khớp RFC 5869 (đưa test vector chuẩn vào).
- [ ] Seal → unseal round-trip trả đúng plaintext ban đầu.
- [ ] **Sai một bit ở ciphertext → GCM tag fail → `prov_seal_open()` trả false.**
- [ ] **Sai một bit ở AAD → fail.**
- [ ] **Sai oob → fail.**
- [ ] Nonce sai độ dài, buffer ngắn hơn `1+12+16` → từ chối, không đọc ngoài biên.
- [ ] Base32 round-trip 16 byte → 26 ký tự → 16 byte, chuỗi sinh ra chỉ chứa `A-Z2-7`.
- [ ] Chuỗi QR sinh ra **≤ 49 ký tự** và chỉ chứa tập alphanumeric của QR
      (đây là test bảo vệ ràng buộc kích thước ở §3.2 — nếu ai đó đổi format làm QR
      không vừa OLED, test này phải đỏ).
- [ ] Plaintext sau unseal đưa vào `provisioning_parse_config()` phải parse thành công,
      và một plaintext dị dạng phải bị parser từ chối (test tích hợp hai module).

### PHASE 2 — Vẽ QR trên node

- [ ] Nhúng **`qrcodegen`** (Nayuki, C, public domain, ~1000 dòng, không dependency).
      Không tự viết encoder QR.
- [ ] `display_ssd1306`: thêm API public `display_ssd1306_show_qr(const uint8_t *qr, int size)`
      dùng lại `set_pixel()` + `flush_framebuffer()` sẵn có. 2 px/module, căn giữa.
- [ ] `display_st7789`: thêm `display_st7789_show_qr(...)`, 6 px/module, nền trắng viền
      **quiet zone ≥ 4 module** (thiếu quiet zone là nguyên nhân #1 làm QR không quét được).
- [ ] Máy trạng thái pairing ở §3.3, timeout 120s, wipe oob khi thoát.
- [ ] Kích hoạt: node cửa dùng lệnh `*010#` (theo mẫu `execute_virtual_command`, nhớ đi qua
      `command_dedupe_accept`); node môi trường dùng nút vật lý hoặc lệnh mesh.

**Kiểm chứng:** flash lên board, nhìn màn hình, quét thử bằng điện thoại — chuỗi decode
phải khớp log serial.

### PHASE 3 — Static OOB provisioning phía node

- [ ] **Xoá** `auto_provision_sensor_node()` / tương đương ở node cửa, xoá `s_mesh_net_key`,
      `s_mesh_app_key`, `s_mesh_dev_key_*`.
- [ ] Bật unprovisioned beacon + `ESP_BLE_MESH_CAP_STATIC_OOB`, nạp oob làm static value.
- [ ] **Bỏ `bt_mesh_rpl_reset(true)`** ở đường boot và ở display task của node môi trường
      (nó vô hiệu hoá chống replay của mesh).
- [ ] `esp_ble_mesh_proxy_gatt_enable()` chỉ bật **trong** cửa sổ pairing, tắt sau khi
      provisioned xong.
- [ ] Handler `OP_SET_CONFIG` nhận payload version `0x02` → `prov_seal_open()` →
      `provisioning_parse_config()` → `nvs_config_save()`.
      Payload version `0x01` (plaintext cũ) → **từ chối thẳng**, log cảnh báo.

⚠️ **Bẫy opcode:** bảng `vnd_op[]` trong `node_rfid_finger_print/src/ble_mesh_handler.c`
(dòng ~87-93) hiện đăng ký **trùng opcode `0x04`** hai lần (`ACCESS_STATUS` và `RELAY_CTRL`).
Phía Java `MeshVendorCodec.java` cũng trùng: `OP_ACCESS_STATUS == OP_RELAY_CTRL == 0x04`,
`OP_KEYPAD_CMD == OP_FACE_CHALLENGE_REQUEST == 0x05`. Opcode `0x01`–`0x0A` coi như đã dùng hết.
**Opcode mới dùng từ `0x0B` trở lên.** Sửa xung đột `0x04`/`0x05` nằm ngoài phạm vi —
chỉ ghi lại trong báo cáo, đừng tự sửa kèm.

### PHASE 4 — Provisioner phía gateway

- [ ] Mở rộng `NordicMeshController.provisionNode()` nhận thêm tham số Static OOB 16 byte.
- [ ] Sinh NetKey/AppKey ngẫu nhiên bằng `SecureRandom`, lưu qua Keystore
      (theo mẫu `KeystoreHomeSecretProvider.kt`). **Không hardcode.**
- [ ] Ghép `onCandidate` (kết quả scan BLE) với `NODEID` decode được từ QR —
      chỉ provision đúng thiết bị đó.
- [ ] Viết lại `DashboardActivity.handleProvisionBleNode()`: bỏ toàn bộ hardcode,
      dùng **đúng địa chỉ node được quét** thay vì `destination = 0x0003` cố định.

### PHASE 5 — QR scanner trong app

- [ ] Thêm **ZXing core** (`com.google.zxing:core`, pure Java) vào `libs/mesh/` và khai báo
      `java_import` trong `Android.bp` **theo đúng mẫu `smarthome-gson-2.11.0` đã có**:
      ```
      java_import {
          name: "smarthome-zxing-core-3.5.3",
          jars: ["libs/mesh/core-3.5.3.jar"],
          sdk_version: "current",
      }
      ```
      rồi thêm tên đó vào `static_libs` của `android_app { name: "SmartHomeSystem" }`.
- [ ] ❌ **KHÔNG dùng ML Kit / Google Play Services** — AOSP thuần không có GMS.
- [ ] Decode bằng `PlanarYUVLuminanceSource` đọc **thẳng mặt phẳng Y** của `YuvFrame`.
      Không convert sang `Bitmap` (Pi 4 vốn đã CPU-bound — xem comment tại
      `video/OnnxInferenceService.kt:78`).
- [ ] Giới hạn tần suất decode (~5 fps là đủ) và chỉ chạy khi màn hình quét đang mở.
- [ ] Bổ sung chế độ ưu tiên trong `CameraLifecyclePolicy` để QR và face-unlock không
      tranh camera.

### PHASE 6 — UI Rooms & Zones

Điểm neo chính xác: `SmartHomeSystem/src/com/android/smarthome/gateway/ui/SmartHomeApp.kt:1808`
`RoomDetailScreen` đã lọc node theo phòng và render `DeviceCard(node, click = {}, ...)` —
tham số `click` **hiện đang là lambda rỗng**, panel Wi-Fi expand vào đúng đó:

```kotlin
var expandedNode by remember { mutableStateOf<String?>(null) }
nodes.forEach { node ->
    DeviceCard(
        node = node,
        click = { expandedNode = if (expandedNode == node.nodeId) null else node.nodeId },
        toggle = { controller.sendCommand(node.nodeId, DeviceActions.TOGGLE) },
        delete = { controller.deleteDevice(node.nodeId, node.label) }
    )
    AnimatedVisibility(visible = expandedNode == node.nodeId) {
        WifiConfigPanel(node = node, controller = controller)
    }
}
```

`DeviceCard` khai báo tại `SmartHomeApp.kt:2038`.

Yêu cầu panel:
- [ ] Ô SSID + ô password (`PasswordVisualTransformation`), nút "Cấu hình Wi-Fi".
- [ ] `FLAG_SECURE` khi panel mở → chặn screenshot và screen recording.
- [ ] Trạng thái: chưa ghép nối → hiện nút "Quét QR để ghép nối" thay vì form.
- [ ] Hiển thị tiến trình và lỗi rõ ràng (đang provision / đang gửi / node đang khởi động lại).

### PHASE 7 — Kiểm chứng end-to-end trên phần cứng thật

Xem §8 và §10.

---

## 6. NGUYÊN TẮC VIẾT CODE

### 6.1. Bắt buộc chung

- **TDD thật sự**: viết test đỏ trước, xem nó đỏ, rồi mới code. Với module crypto (Phase 1)
  điều này là **không thương lượng** — code crypto không có test là code sai chưa bị phát hiện.
- **Fail-closed, không fail-open.** Giải mã lỗi → từ chối. Parse lỗi → từ chối. Thiếu khoá →
  từ chối. Tuyệt đối không có nhánh "nếu không có thì dùng giá trị mặc định" cho bất cứ thứ gì
  liên quan đến khoá hay credentials. (Repo đang có sẵn hai lỗi kiểu này: fallback HMAC ở
  `WifiDataReceiver.kt:43-47` và `"00".repeat(32)` ở `CameraConfigStore` — **đừng lặp lại mẫu đó**.)
- **Không hardcode secret** dưới bất kỳ hình thức nào, kể cả giá trị "tạm để test".
- **Không log secret**: không log oob, không log SSID, không log password, không log khoá,
  không log nội dung payload đã giải mã. Kể cả `ESP_LOGD`.
- File 200–400 dòng là vừa, **tối đa 800**. Hàm **dưới 50 dòng**. Không lồng quá 4 tầng —
  dùng early return.
- Viết code **giống code xung quanh**: cùng mật độ comment, cùng cách đặt tên, cùng idiom.
  Không mang phong cách lạ vào.
- Comment giải thích **tại sao**, không giải thích **cái gì**. Mẫu tốt đã có sẵn trong repo:
  xem comment ở `Android.bp` (giải thích vì sao `compile_multilib: "64"`) và ở
  `test/CMakeLists.txt` (giải thích vì sao phải strip `-DNDEBUG`).

### 6.2. Riêng cho C (firmware)

- Bật `-Wall -Wextra -Werror` cho mọi target test mới (khuôn đã có sẵn trong `CMakeLists.txt`).
- Mọi hàm nhận buffer phải nhận kèm độ dài, và **kiểm tra độ dài trước khi đọc**.
- `memset()` về 0 mọi vùng nhớ chứa oob/khoá/password ngay khi dùng xong.
  Cân nhắc `mbedtls_platform_zeroize()` để trình biên dịch không tối ưu mất lệnh xoá.
- **Không** dùng mẫu `offset += snprintf(buf + offset, SIZE - offset, ...)` —
  `snprintf` trả về độ dài *đáng lẽ ghi*, không phải độ dài *đã ghi*; mẫu này đang gây
  heap overflow thật ở `api_credentials_get_handler`. Luôn clamp `offset` trước khi trừ.
- Không `vTaskDelay()` bên trong `esp_event` handler (lỗi này đang tồn tại ở
  `node_sensor_enviroment/src/wifi_manager.c:20-27`, đừng lặp lại).
- oob **chỉ nằm ở RAM**, không bao giờ `nvs_set_*`.

### 6.3. Riêng cho Kotlin/Java (app)

- **Password dùng `CharArray`/`ByteArray`, không dùng `String`.** `String` bất biến, nằm lại
  trong heap tới khi GC dọn — dump memory là ra. `fill(0)` ngay sau khi mã hoá xong.
- **Callback từ service luôn phải hop về main thread trước khi chạm Compose state hoặc Toast.**
  `SmartHomeGatewayService` trả kết quả từ `httpExecutor` (`newCachedThreadPool`).
  Mẫu đúng đã có sẵn: `SmartHomeController.submitKeypadCommand` (`:252`) và
  `fetchNodeCredentials`/`deleteNodeCredential` (`:268-297`) đều bọc `mainHandler.post { }`.
  Bỏ qua điều này từng làm crash app thật (`Can't toast on a thread that has not called
  Looper.prepare()`), và exception còn bị `catch (e: Exception)` nuốt mất khiến lỗi khó lần.
- Credentials **không được** ghi vào SharedPreferences thường, **không** đẩy lên Firestore/
  Realtime DB. Chỉ Keystore.
- Dùng `SecureRandom` cho mọi khoá/nonce, không `Random`.
- Ưu tiên bất biến: trả về bản sao mới thay vì sửa tại chỗ.

---

## 7. SKILL NÊN DÙNG (và dùng lúc nào)

| Thời điểm | Skill | Lý do |
|---|---|---|
| Ngay đầu, trước khi đụng code | `superpowers:writing-plans` | Biến tài liệu này thành plan có checkbox theo dõi được. |
| Nếu muốn lệch khỏi kiến trúc ở §3 | `superpowers:brainstorming` | Đừng tự ý đổi thiết kế crypto — brainstorm rồi hỏi lại chủ dự án. |
| Khi bắt đầu thực thi plan | `superpowers:executing-plans` | Có checkpoint review giữa các phase. |
| **Mỗi phase, không bỏ qua** | `superpowers:test-driven-development` | Bắt buộc, đặc biệt Phase 1. |
| Khi firmware/app hành xử lạ | `superpowers:systematic-debugging` | Đọc bằng chứng trước, đừng đoán rồi sửa bừa. |
| Trước khi tuyên bố xong bất cứ phase nào | `superpowers:verification-before-completion` | **Bằng chứng trước, khẳng định sau.** Không nói "đã xong" khi chưa chạy lệnh và nhìn output. |
| Sau khi code xong mỗi phase | `superpowers:requesting-code-review` | |
| Review Kotlin/Compose (Phase 5-6) | `/kotlin-review` | |
| Review C firmware (Phase 1-3) | `/code-review` | Chưa có c-reviewer riêng. |
| Sau Phase 4 và sau Phase 7 | `/security-review` | Bắt buộc — đây là code xử lý credentials và crypto. |
| Trước khi bàn giao lại | `/find-bugs` | Quét toàn bộ diff của nhánh. |
| Khi build lỗi | `/kotlin-build` (app) | Sửa tối thiểu, không refactor kiến trúc để chữa build. |
| Khi tìm code trong `SmartHomeSystem/` | `codegraph explore "<câu hỏi>"` | Đã có index; nhanh hơn grep. Hai node ESP32 chưa index. |

Ngoài ra, global rules của máy này yêu cầu: **không tự gọi sub-agent (Agent tool) trừ khi
chủ dự án yêu cầu**, và **không chạy workflow/deep-research trừ khi được yêu cầu**.

---

## 8. BUILD / NẠP / TEST

### 8.1. Host test (nhanh nhất, chạy liên tục trong lúc code)

```sh
cd /home/huynn/smart_home
cmake -S node_rfid_finger_print/test -B /tmp/acc-tests
cmake --build /tmp/acc-tests
ctest --test-dir /tmp/acc-tests --output-on-failure

cmake -S node_sensor_enviroment/test -B /tmp/env-tests
cmake --build /tmp/env-tests
ctest --test-dir /tmp/env-tests --output-on-failure
```

⚠️ **Dọn thư mục build trước khi chạy host test** nếu vừa build firmware — artefact của
PlatformIO lẫn vào sẽ gây lỗi link khó hiểu.

### 8.2. Firmware ESP32-S3

⚠️ **Dùng đường dẫn tuyệt đối `~/.platformio/penv/bin/pio`** — lệnh `pio` trên `PATH` của
máy này bị hỏng.

```sh
cd /home/huynn/smart_home/node_rfid_finger_print     # hoặc node_sensor_enviroment
~/.platformio/penv/bin/pio run -e esp32-s3-devkitc-1
~/.platformio/penv/bin/pio run -e esp32-s3-devkitc-1 -t upload
~/.platformio/penv/bin/pio device monitor -b 115200
```

⚠️ **Giữ nguyên hook `fix_app_upload_offset.py`.** Builder `espressif32` nạp app sai địa chỉ
(`0x210000` thay vì partition factory `0x20000`); hook này sửa lại. Gỡ hook = node không boot.

### 8.3. App AOSP

```sh
cd /home/huynn/aosp/source
systemd-run --user --scope -p ManagedOOMMemoryPressure=auto -p ManagedOOMSwap=auto \
  bash scripts/build_smarthome.sh SmartHomeSystem
```

Nạp qua Wi-Fi ADB (khuyên dùng):
```sh
bash scripts/install_smarthome.sh 192.168.16.122      # thay bằng IP thật của RPi4
```

Nạp qua cáp USB:
```sh
adb root && adb remount
adb push /home/huynn/aosp/source/out/target/product/rpi4/system/priv-app/SmartHomeSystem/ /system/priv-app/
adb shell am force-stop com.android.smarthome
adb shell am start -n com.android.smarthome/.gateway.ui.DashboardActivity
```

### 8.4. Quan sát khi chạy

```sh
adb logcat -s CameraAccessController:V NordicMeshController:V SmartHomeController:V
adb exec-out screencap -p > /tmp/rpi_screenshot.png
```

⚠️ Khi xem log, **kiểm tra luôn là không có secret nào lọt ra**. Nếu thấy SSID hoặc password
trong logcat hay serial monitor thì đó là **bug chặn phát hành**, sửa ngay.

---

## 9. NHỮNG CÁI BẪY ĐÃ BIẾT

1. `pio` trên PATH hỏng → luôn dùng `~/.platformio/penv/bin/pio`.
2. Hook `fix_app_upload_offset.py` bắt buộc phải giữ (§8.2).
3. `provisioning_parser.c` **chỉ có ở node môi trường**, node cửa chưa có → phải port sang.
4. Opcode `0x04` bị đăng ký trùng trong `vnd_op[]` của node cửa; `0x01`–`0x0A` coi như đã dùng
   hết → **opcode mới bắt đầu từ `0x0B`**.
5. QR trên SSD1306 chỉ vừa nếu giữ đúng định dạng alphanumeric ≤ 49 ký tự (§3.2).
   **Quiet zone ≥ 4 module**, thiếu là không quét được.
6. Camera bị tranh chấp giữa QR scanner và face-unlock → phải xử lý trong `CameraLifecyclePolicy`.
7. Callback của `SmartHomeGatewayService` chạy trên thread pool → phải `mainHandler.post { }`
   trước khi chạm Compose/Toast (§6.3).
8. `bt_mesh_rpl_reset(true)` đang được gọi mỗi lần boot ở cả hai node — **phải bỏ**, nếu không
   chống replay của mesh coi như tắt.
9. Secure Boot / Flash Encryption / NVS Encryption **đang tắt** ở cả hai node
   (`# CONFIG_SECURE_BOOT is not set`, v.v.). Kiến trúc này không phụ thuộc vào chúng, nhưng
   **hãy đề xuất bật NVS Encryption** ở cuối — vì password Wi-Fi sau khi provisioned nằm
   plaintext trong NVS và `esptool read_flash` đọc được. Đây là quyết định của chủ dự án
   (bật flash encryption là **thao tác một chiều, đốt efuse, không hoàn tác được**) →
   **phải hỏi trước, tuyệt đối không tự bật**.
10. AOSP không có Google Play Services → ML Kit vô dụng, dùng ZXing.

---

## 10. ĐỊNH NGHĨA HOÀN THÀNH

Chỉ được tuyên bố xong khi **đã chạy lệnh và nhìn thấy output**, không phải khi "code trông có vẻ đúng".

**Chức năng**
- [ ] Node hiện QR trên màn hình khi vào chế độ pairing; QR hết sau 120s.
- [ ] Camera RPi4 quét được QR đó qua app; decode ra đúng `TYPE`/`NODEID`.
- [ ] Provisioning hoàn tất với Static OOB; node nhận NetKey/AppKey **sinh ngẫu nhiên**.
- [ ] Rooms & Zones → chọn phòng → chạm node → panel Wi-Fi xổ ra đúng như mô tả.
- [ ] Nhập SSID/password → node nhận được, lưu NVS, khởi động lại và **kết nối Wi-Fi thành công**.
- [ ] Node môi trường sau đó gửi telemetry lên gateway bình thường.

**Bảo mật (mỗi mục cần bằng chứng cụ thể)**
- [ ] `grep -rn` toàn repo: **không còn** Wi-Fi SSID/password/NetKey/AppKey/DevKey hardcode.
- [ ] Giải mã sai (sai oob / sai tag / sai AAD) → node **từ chối**, có test chứng minh.
- [ ] `adb logcat` và serial monitor trong suốt một phiên provisioning đầy đủ:
      **không có** SSID, password, oob, hay khoá nào xuất hiện.
- [ ] Payload `OP_SET_CONFIG` bắt được trên sóng là **ciphertext** — dán một mẫu hex vào báo cáo.
- [ ] Payload version `0x01` (plaintext cũ) bị từ chối.
- [ ] oob không tồn tại trong NVS sau khi provisioning xong (dump NVS để chứng minh).

**Chất lượng**
- [ ] Toàn bộ host test xanh, kể cả các suite cũ (không được làm hỏng cái đang chạy).
- [ ] Test crypto có đủ các ca ở Phase 1, bao gồm cả ca âm tính.
- [ ] `/security-review` và `/kotlin-review` đã chạy, các mục CRITICAL/HIGH đã xử lý.
- [ ] Không file nào vượt 800 dòng, không hàm nào vượt 50 dòng.

**Bàn giao**
- [ ] Cập nhật phần Sequence Diagram trong `README.md` (mục `## 🔁 Sequence Diagram`) —
      thay sơ đồ provisioning `OP_SET_CONFIG` cũ bằng luồng QR + Static OOB mới.
- [ ] Viết `docs/QR_PROVISIONING_GUIDE.md`: hướng dẫn người dùng cuối ghép nối node.
- [ ] Báo cáo lại: đã làm gì, cái gì chưa làm và vì sao, cái gì cần chủ dự án quyết định
      (đặc biệt là NVS Encryption ở §9.9).
- [ ] **Không commit/push trừ khi được yêu cầu rõ.**

---

## 11. KHI NÀO PHẢI DỪNG LẠI VÀ HỎI

- Muốn thay đổi thiết kế crypto ở §3 (đổi thuật toán, bỏ một lớp, đổi cách dẫn xuất khoá).
- Phát hiện kiến trúc này không khả thi trên phần cứng thật (ví dụ Nordic mesh lib không cho
  truyền Static OOB) → báo ngay kèm bằng chứng, đừng lặng lẽ hạ chuẩn bảo mật để cho chạy được.
- Định bật Secure Boot / Flash Encryption (**thao tác một chiều, đốt efuse**).
- Định sửa các lỗ hổng ngoài phạm vi ở §4.2.
- Bất cứ lúc nào phải chọn giữa "chạy được" và "không lộ SSID/password" — **luôn hỏi**,
  vì đó là ràng buộc gốc của toàn bộ nhiệm vụ này.
