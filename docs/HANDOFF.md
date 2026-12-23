# HANDOFF — Trạng thái QR Wi-Fi Provisioning (2 node ESP32-S3 + app AOSP)

> Cập nhật: **2026-08-26**. Tài liệu này viết để dán sang một conversation khác:
> nó nói rõ **đã xong gì / chưa xong gì**, quy trình build–nạp–debug, và toàn bộ
> luồng QR → BLE → Wi-Fi để người tiếp theo hiểu ngay mà không cần đọc lại code.
>
> Mọi khẳng định dưới đây đều đã được kiểm chứng bằng cách chạy test / đọc code /
> bắt log serial thật. Chỗ nào **chưa kiểm chứng được** đều ghi rõ là chưa.

---

## 0. TL;DR

| Hạng mục | Trạng thái |
|---|---|
| Node ACCESS (`node_rfid_finger_print`, mesh `0x0002`) | ✅ Build + nạp + boot-verify OK, 15/15 test |
| Node ENV (`node_sensor_enviroment`, mesh `0x0003`) | ✅ 9/9 test. **Chưa nạp lại** (chỉ file test đổi, firmware không đổi) |
| App AOSP `SmartHomeSystem` | ✅ Build OK, 103/103 JVM test. **Chưa deploy được APK mới lên Pi 4** |
| Sinh QR trên node | ✅ Hoàn chỉnh |
| Quét QR trên app (camera + dán tay) | ✅ Hoàn chỉnh |
| Provisioning BLE Mesh Static OOB | ✅ Hoàn chỉnh (nối dây end-to-end, có fail-closed) |
| Gửi Wi-Fi config đã mã hoá xuống node | ✅ Hoàn chỉnh |
| Node nhận → giải mã → lưu NVS → join Wi-Fi | ✅ Hoàn chỉnh |
| **Chạy thật end-to-end trên phần cứng** | ❌ **CHƯA NGHIỆM THU** — bị chặn ở khâu deploy APK (mục 6.1) |

Nói gọn: **code đã đủ và đã xanh ở mọi tầng kiểm thử tự động, nhưng vòng thật
"quét QR bằng tablet → node lên Wi-Fi" chưa được chạy một lần nào với APK mới nhất**,
vì Pi 4 mất kết nối ADB. Đây là việc số 1 cần làm ở conversation kế tiếp.

---

## 1. Đã làm được — 3 bug đã tìm ra và sửa

Cả ba đều thuộc **cùng một lớp lỗi**: các hằng số độ dài trường phải khớp nhau
giữa 3 codebase (`node_rfid_finger_print`, `node_sensor_enviroment`,
`SmartHomeSystem`) nhưng đã trôi lệch nhau, và khi lệch thì **hỏng câm** trong lúc
ghép đôi QR. Lớp lỗi này được ghi lại ở memory `provisioning-bound-drift-class`.

### 1.1 QR node-id length cliff (đã sửa trước đó)
QR dùng **alphanumeric mode** (charset `0-9 A-Z space $%*+-./:`, 5.5 bit/ký tự) để
payload 51 ký tự lọt Version 3 / ECC-M (29×29). Nếu node-id có chữ thường hoặc dấu
`_`, qrcodegen rơi xuống **byte mode** (v3-M chỉ chứa 32 byte) → không encode nổi.
Vì vậy `is_valid_node_id()` cấm chữ thường và `_`.

### 1.2 SSID 32 ký tự bị node ACCESS từ chối — **sửa 2026-08-26**

| | ACCESS (trước) | ENV | Chuẩn |
|---|---|---|---|
| `nvs_config_t.wifi_ssid` | `char[32]` | `char[33]` | IEEE 802.11-2020 §7.3.2.1: SSID tới **32 octet** |

`parse_field()` trong `provisioning_parser.c` từ chối trường có
`length >= destination_size` (vì còn phải chứa NUL). Nên với `[32]`, một SSID hợp lệ
đúng 32 ký tự làm node ACCESS **từ chối vĩnh viễn**, trong khi node ENV ghép đôi
bình thường với cùng một mã QR.

**Sửa:**
- [`node_rfid_finger_print/include/nvs_config.h`](../node_rfid_finger_print/include/nvs_config.h) — `wifi_ssid[32]` → `[33]`.
  Không cần migrate NVS vì `nvs_config.c` dùng `nvs_set_str`/`nvs_get_str` theo từng key.
- [`node_rfid_finger_print/src/wifi_manager.c`](../node_rfid_finger_print/src/wifi_manager.c) — điểm cắt cụt **thứ hai**:
  `strlcpy()` vào `wifi_config.sta.ssid` (32 octet) luôn ghi thêm NUL nên cắt SSID
  32 ký tự xuống 31 → join thất bại với AP có thật. Thay bằng `strnlen` + `memcpy`
  đúng độ dài, và **từ chối tường minh** nếu > 32 octet (`esp_wifi` đọc `sta.ssid`
  là 32 octet, không cần NUL, và `wifi_config` đã được zero-init).

**Test chốt lại:** `test_config_ssid_length_boundary()` trong `test_prov_seal.c` của
**cả hai node** — duyệt SSID dài 1..32 (phải parse được và round-trip đúng) và
khẳng định 33 bị từ chối. Test này **đã được chứng minh là bắt được bug**: revert
về `[32]` thì nó abort ngay ở case 32 octet (exit code 134).

### 1.3 Ràng buộc độ dài trường không còn trôi lệch — **sửa 2026-08-26**

Trước đây gateway cho phép regex tới 128 ký tự trong khi slot của node chỉ 63;
`authKey` **hoàn toàn không có giới hạn**; và không chỗ nào kiểm tra trần plaintext
255 byte mà `provisioning_parse_config()` áp.

Firmware **không tràn** — nó fail-closed và trả `MESH_VND_CFG_STATUS_BAD_CONTENT`
(0x04). Vấn đề là **cùng một byte cho mọi nguyên nhân**: room-id quá dài không phân
biệt được với gateway IP sai hay auth-key quá ngắn, và **credential đã bay qua sóng
rồi mới biết**.

**Sửa:** [`MeshConfigSealer.kt`](../SmartHomeSystem/src/com/android/smarthome/mesh/MeshConfigSealer.kt) thêm hằng số + `require()` **ngay tại chỗ ráp plaintext**,
nêu đích danh trường nào và dài bao nhiêu (không bao giờ nêu giá trị), và
`Arrays.fill(...)` xoá `ssidBytes`/`passBytes` trước khi ném lại lỗi:

| Trường | Slot node | Dải chấp nhận |
|---|---|---|
| `ssid` | `char[33]` | 1..32 |
| `password` | `char[64]` | 8..63 |
| `gatewayIp` | `char[16]` | 7..15 |
| `nodeId` | `char[64]` | 1..63 |
| `roomId` | `char[64]` | 1..63 |
| `authKey` | `char[65]` | 32..64 |
| toàn bộ plaintext | — | ≤ 255 |

[`QrProvisioningCoordinator.kt`](../SmartHomeSystem/src/com/android/smarthome/mesh/QrProvisioningCoordinator.kt) nay **hiển thị message đó cho người dùng**
(`"Không thể mã hoá cấu hình: <chi tiết>"`) — đây là thứ duy nhất phân biệt được
"room id quá dài" với "node ngoài tầm sóng".

Test: `testSealConfigRejectsFieldsTheNodeCannotStore()` trong `MeshConfigSealerTest.java`.

> **Ghi chú khi thêm bound mới:** 5 test cũ đã fail sau khi thêm ràng buộc, vì
> fixture của chúng seal `"PASS"` (4 ký tự) và `"K1"` (2 ký tự) — những giá trị mà
> firmware **chưa bao giờ chấp nhận**. Tôi sửa **fixture**, không nới bound, vì bound
> đang phản chiếu đúng cái firmware thực thi.

### 1.4 Các file đã rà kỹ, **không có lỗi**
- [`WifiDataReceiver.kt`](../SmartHomeSystem/src/com/android/smarthome/gateway/WifiDataReceiver.kt) (245 dòng, đọc hết) — HTTP parser đã gia cố tốt:
  `MAX_HEADER_LINE_BYTES` 8K, `MAX_HEADER_BYTES` 32K, `MAX_HEADER_COUNT` 64,
  `MAX_BODY_BYTES` 64K, từ chối header trùng, ép Content-Type/Content-Length,
  xác thực HMAC, `IDENTIFIER_PATTERN` trên nodeId/roomId.
- `node_*/src/provisioning_parser.c` — `diff` cho ra **giống hệt nhau từng byte** giữa 2 node.
- `node_*/include/mesh_vendor_opcodes.h` — **giống hệt nhau từng byte**, có `_Static_assert(b0 <= 0x3F)`.
- `AndroidManifest.xml` — `neverForLocation` đã có, không còn `ACCESS_*_LOCATION`.
- Mối lo `TX/RX_SEG_MSG_COUNT 1` bên ENV: **không phải vấn đề**. ENV chỉ TX 1 byte
  STATUS, `ACCESS_STATUS` 8 byte (+3 byte vendor opcode = đúng 11 byte → không bao giờ
  bị segment). `OP_SET_CONFIG` là bản tin segmented **duy nhất** đi vào, nên
  reassembly count 1 là đủ.

---

## 2. Luồng end-to-end — QR sinh ra và Wi-Fi đi xuống như thế nào

### 2.1 Phía NODE — sinh QR

**3 cách mở cửa sổ ghép đôi** (cửa sổ **120 s**, `PAIRING_TIMEOUT_MS`):

| Cách | ACCESS | ENV |
|---|---|---|
| Tự động khi boot mà chưa provisioned | `main.c:1513` | `main.c:605` |
| Giữ nút **BOOT (GPIO0)** đủ `PAIRING_BUTTON_HOLD_MS` | `main.c:689` | `main.c:185` |
| Virtual Keypad gõ `*010#` | `main.c:1930` | — |

Giữ BOOT hoạt động **cả trên node đã provisioned** (để chuyển sang mạng khác).

**`pairing_fsm_start(node_type, node_id)` làm gì:**
1. Sinh **OOB 16 byte ngẫu nhiên trong RAM** (không bao giờ chạm flash).
2. `prov_qr_format()` ráp chuỗi `SH1:<TYPE>:<NODEID>:<BASE32_OOB>`
   (Base32 RFC 4648, 26 ký tự ↔ 16 byte).
3. Callback `display_qr` vẽ QR: ACCESS → `display_ssd1306_show_qr()` (SSD1306),
   ENV → ST7789. Encode bằng `qrcodegen_encodeText(..., Ecc_MEDIUM, VERSION_MIN, 3, Mask_AUTO, true)`
   — tham số cuối `true` = **cho phép boost ECC**, và giới hạn version 3 chính là lý do
   node-id phải viết HOA không dấu gạch dưới (mục 1.1).
4. Bật **unprovisioned beacon với Static OOB**, kèm NODEID trong beacon để gateway
   nhắm đúng node vừa quét chứ không phải bất kỳ node chưa provisioned nào.
5. `pairing_fsm_tick()` đếm giờ; hết 120 s thì **wipe OOB** khỏi RAM.

> **Quy tắc bắt buộc:** không bao giờ log `qr_text` hay Base32 OOB. Xem comment ở
> `ble_mesh_handler.c:158`. Nếu `display_qr` trả `false` (không có màn, lỗi I2C/SPI,
> encoder tràn) thì **phải huỷ phiên**, không được để beacon phát ra trong khi
> không ai đọc được secret.

> ⚠️ **Điều kiện tiên quyết:** node phải bật `CONFIG_BLE_MESH_PB_GATT=y`.
> Nordic Android Mesh SDK **chỉ nói PB-GATT/Proxy**, không nói PB-ADV. Thiếu cờ này
> thì ghép đôi **im lặng không bao giờ bắt đầu**. (memory: `mesh-pairing-requires-pb-gatt`)

### 2.2 Phía APP — quét QR và đẩy config

Chuỗi gọi đã được xác minh nối dây đầy đủ:

```
QrCameraPreview.kt:119  (quét camera)
SmartHomeApp.kt:1945    (dán tay)
        │
        ▼
QrPairingCodec.parseQrData()      ← tách SH1:TYPE:NODEID:BASE32, validate node-id, decode Base32
        │
        ▼
Dialog nhập SSID + password Wi-Fi
        │
        ▼
SmartHomeGatewayService.provisionBleNodeWithQr()   (:225)
        │   fail-closed nếu: thiếu mesh service / thiếu gateway IP / thiếu GatewayIngestSecret
        ▼
BleMeshService.provisionWithQr()                   (:182)
        ▼
QrProvisioningCoordinator.start()                  (:90)
        │   ① provisioning BLE Mesh bằng Static OOB vừa decode từ QR
        │   ② sau khi node có unicast address:
        ▼
MeshVendorCodec.encodeSealedSetConfig()            (:78)
        ▼
MeshConfigSealer.sealConfig()      ← chỗ áp ràng buộc ở mục 1.3
```

**Mã hoá (sealed provisioning):**
```
K_seal     = HKDF-SHA256(IKM = oob[16], salt = node_uuid[16],
                         info = "smarthome-wifi-seal-v1", L = 32)
wire       = [0x02] [nonce 12B] [ciphertext] [tag 16B]     ← AES-256-GCM
AAD        = node_uuid (16 byte)
plaintext  = ssid\0 password\0 gatewayIp\0 nodeId\0 roomId\0 authKey\0
```

`node_uuid` **bắt buộc** là UUID Mesh thật 16 byte của node lấy từ `getNodeUuid()` —
tuyệt đối không được bịa/tổng hợp, vì nó là AAD ràng gói tin vào đúng node đó.

`QrProvisioningCoordinator.finish()` (dòng 217-231) **zeroize `oobSecret`, `ssid`,
`password` trên mọi nhánh kết thúc** — đã kiểm tra từng nhánh.

### 2.3 Phía NODE — nhận config

```
OP_SET_CONFIG (vendor opcode)
   ▼
kiểm tra byte đầu == 0x02   → nếu không: MESH_VND_CFG_STATUS_BAD_VERSION (0x01)
   ▼  (firmware PHẢI tiếp tục từ chối mọi payload không phải 0x02 — không được
       thêm encoder OP_SET_CONFIG dạng plaintext)
đang trong cửa sổ pairing?  → nếu không: NOT_PAIRING (0x02)
   ▼
prov_seal_open()  (HKDF + AES-256-GCM, AAD = node_uuid)
   ▼                              thất bại → DECRYPT_FAILED (0x03)
provisioning_parse_config()   ← validate UTF-8, cấm ký tự điều khiển,
   ▼                             inet_aton/inet_pton cho gateway IP
   │                             thất bại → BAD_CONTENT (0x04)
ghi NVS (nvs_config)          → thất bại → STORAGE_FAILED (0x05)
   ▼
OK (0x00) → reboot → join Wi-Fi → POST telemetry HTTP tới <gatewayIp>:8080 kèm HMAC
```

**Bảng vendor opcode** (`ESP_BLE_MESH_MODEL_OP_3(b0, cid)`, `COMPANY_ID = 0x02e5`):

| b0 | Tên | Ghi chú |
|---|---|---|
| `0x01` | `SET_CONFIG` | app → node, sealed |
| `0x02` | `STATUS` | |
| `0x03` | `KEYPAD_ACT` | |
| `0x04` | `RELAY_CTRL` | |
| `0x05` | `KEYPAD_CMD` | |
| `0x06`–`0x09` | `FACE_*` | |
| `0x0A` | `KEYPAD_ALT` | **reserved, chưa hiện thực** |
| `0x0B` | `ACCESS_STATUS` | node → node, group `0xC001` |
| `0x0C` | `FACE_CHALLENGE_REQUEST` | |
| `0x0D` | `NEXT_FREE` | opcode kế tiếp còn trống |

---

## 3. Quy trình BUILD / NẠP / DEBUG — NODE

### 3.1 ⚠️ Nhận diện board TRƯỚC KHI nạp (bắt buộc)

**Thứ tự `/dev/ttyACM*` KHÔNG ổn định** — đã từng nạp ngược 2 node vì tin vào nó.
Luôn nhận diện bằng **USB serial**:

| Node | USB serial | Đường dẫn ổn định |
|---|---|---|
| ENV (`node_sensor_enviroment`) | `<ENV_USB_SERIAL>` | `/dev/serial/by-id/usb-1a86_USB_Single_Serial_<ENV_USB_SERIAL>-if00` |
| ACCESS (`node_rfid_finger_print`) | `<ACCESS_USB_SERIAL>` | `/dev/serial/by-id/usb-1a86_USB_Single_Serial_<ACCESS_USB_SERIAL>-if00` |

Nếu quên serial, bắt boot banner qua từng cổng rồi grep:
- ENV → `NODE-ENV-01`, `BME680`, `ST7789`
- ACCESS → `NODE-ACCESS-01`, `RFID`, `SSD1306`

```bash
ls -l /dev/serial/by-id/            # xem serial nào đang cắm
```

### 3.2 Build + nạp

```bash
# LUÔN dùng pio trong venv. Lệnh `pio` trên PATH bị hỏng.
PIO=~/.platformio/penv/bin/pio

# --- Node ACCESS ---
cd /home/huynn/smart_home/node_rfid_finger_print
$PIO run
$PIO run -t upload --upload-port /dev/serial/by-id/usb-1a86_USB_Single_Serial_<ACCESS_USB_SERIAL>-if00
$PIO device monitor -p /dev/serial/by-id/usb-1a86_USB_Single_Serial_<ACCESS_USB_SERIAL>-if00 -b 115200

# --- Node ENV ---
cd /home/huynn/smart_home/node_sensor_enviroment
$PIO run
$PIO run -t upload --upload-port /dev/serial/by-id/usb-1a86_USB_Single_Serial_<ENV_USB_SERIAL>-if00
```

> **Offset upload khác nhau giữa 2 node — đừng copy hook qua lại.**
> PlatformIO suy ra sai offset app (`0x210000`) từ `partitions.csv`, trong khi bảng
> partition đã flash boot factory app ở `0x20000`. `board_upload.offset_address`
> **một mình là không đủ** vì `builder/main.py:_parse_partitions()` ghi đè nó lúc
> `checkprogsize`. Mỗi node có hook riêng:
> - ACCESS: `extra_scripts = post:scripts/fix_espidf_upload_offset.py`
> - ENV: `extra_scripts = post:fix_app_upload_offset.py` + `board_upload.offset_address = 0x20000`

> **Monitor không được giả lập nút BOOT.** ACCESS đặt `monitor_dtr = 0` /
> `monitor_rts = 0` vì GPIO0 là input bảo trì/enrollment có chủ đích.

### 3.3 Test host của node

```bash
cd /home/huynn/smart_home/node_rfid_finger_print
rm -rf .pio/build test/.pio 2>/dev/null    # dọn trước khi chạy host test
$PIO test -e native            # ACCESS: 15/15
cd ../node_sensor_enviroment
$PIO test -e native            # ENV: 9/9
```

---

## 4. Quy trình BUILD / NẠP / DEBUG — APP AOSP

### 4.1 ⚠️ CÓ HAI BẢN CLONE — đây là bẫy lớn nhất

| Đường dẫn | Vai trò |
|---|---|
| `/home/huynn/smart_home/SmartHomeSystem` | **repo làm việc** — nơi bạn sửa code |
| `/home/huynn/aosp/source/packages/apps/SmartHomeSystem` | **nơi Soong thật sự build** |

Sửa ở repo làm việc mà **không rsync** thì build im lặng dùng source cũ:

```bash
rsync -a --delete --exclude '.git' \
  /home/huynn/smart_home/SmartHomeSystem/ \
  /home/huynn/aosp/source/packages/apps/SmartHomeSystem/
```

(memory: `aosp-two-clone-rsync`)

### 4.2 Build

```bash
cd /home/huynn/aosp/source
source build/envsetup.sh
lunch aosp_rpi4-bp1a-userdebug          # KHÔNG dùng trunk_staging
ALLOW_MISSING_DEPENDENCIES=true m SmartHomeSystem
```

> ⚠️ **Phải là `bp1a`, không phải `trunk_staging`.** `trunk_staging` để SDK chưa
> finalize nên APK khai báo codename "Baklava"; PackageManager sẽ **xoá sạch package**
> sau khi reboot. `lunch` target phải khớp `ro.build.id` trên thiết bị (BP1A...).
> (memory: `aosp-lunch-release-config`)
>
> `ALLOW_MISSING_DEPENDENCIES=true` là bắt buộc vì `device/brcm/rpi4` thiếu vài module.
>
> Build **chỉ Soong (`Android.bp`)** — không Gradle, không Maven.

### 4.3 Test JVM của gateway

`SmartHomeSystemUnitTests` là module `java_test_host` → chạy JVM thuần, không cần
thiết bị/emulator:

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
# → OK (103 tests)
```

> ⚠️ **Bất cứ thứ gì test chạm tới đều phải nằm trong `srcs` của module.** Module này
> là JVM thuần: không có class `android.*`, không có dependency của app trên classpath.
> Test nào có subject bị thiếu sẽ fail kiểu `package <X> does not exist`, làm **cả
> module ngừng biên dịch** → **mọi test khác cũng ngừng chạy, trong im lặng**, vì
> `m SmartHomeSystem` vẫn thành công.
>
> Đó đúng là chuyện đã xảy ra với `QrCodeScannerTest`: subject của nó, `QrCodeScanner`,
> kéo theo `android.graphics.Bitmap` + ZXing nên không bao giờ liệt kê được. Đã sửa
> bằng cách tách nửa wire-format thuần sang `camera/QrPairingCodec.kt`
> (`ParsedQrPayload`, `parseQrData`, `isValidNodeId`, `decodeBase32`), còn
> `QrCodeScanner` chỉ giữ phần decode frame và uỷ quyền sang đó.
> **Logic parse mới phải viết trong `QrPairingCodec`** — đẩy ngược về `QrCodeScanner`
> là lại rơi khỏi test build.

### 4.4 Deploy lên Pi 4

```bash
cd /home/huynn/smart_home
./deploy_aosp.sh 192.168.x.122:<PORT>
```

Script này: `adb connect` → remount `/` rw → push APK/odex/vdex vào `/data/local/tmp`
→ copy vào `/system/priv-app/SmartHomeSystem/` → `chmod 644` + `chcon` →
`pm grant` CAMERA + BLUETOOTH_{CONNECT,SCAN,ADVERTISE} → force-stop + start.

Sau khi deploy, kiểm chứng:
```bash
adb -s $DEV shell dumpsys package com.android.smarthome | grep -i permission
# Phải KHÔNG còn ACCESS_FINE_LOCATION / ACCESS_COARSE_LOCATION
adb -s $DEV shell settings get secure location_mode      # để 0 và BLE scan vẫn phải thấy node
```

### 4.5 Debug app

```bash
DEV=192.168.x.122:<PORT>
adb -s $DEV logcat -d | grep -E "QrProvisioning|MeshConfigSealer|NordicMesh|BleMeshService" | tail -40
adb -s $DEV exec-out screencap -p > /tmp/rpi4_live_screen.png
```

Kiểm tra gateway HTTP còn sống: cổng **8080** (`WifiDataReceiver`).

---

## 5. Ghi chú về BLE / Wi-Fi cần nhớ

- **PB-ADV** (beacon AD type `0x2B`) vs **PB-GATT** (Mesh Provisioning Service `0x1827`).
  Nordic Android Mesh SDK **chỉ PB-GATT/Proxy**. Node phải bật cả hai bearer.
- **`neverForLocation` là load-bearing, không phải chuyện thẩm mỹ.** Thiếu nó, platform
  coi mọi BLE scan là suy ra vị trí; khi `location_mode == 0` nó **âm thầm bỏ hết kết
  quả scan** — không exception, không `onScanFailed`, chỉ có `Total number of results: 0`
  trong `dumpsys bluetooth_manager`. Gateway sẽ không bao giờ thấy node và ghép đôi QR
  không thể bắt đầu, **không có gì trong log giải thích tại sao**.
  Điều kiện tiên quyết `location_mode` đã được gỡ bỏ ngày 2026-08-26 nhờ cờ này.
- **Access PDU không segment tối đa 11 byte.** `ACCESS_STATUS_LINK_PAYLOAD_LEN` = 8
  (+3 byte vendor opcode = đúng 11) nên không bao giờ bị segment.
  `CONFIG_BLE_MESH_RX_SDU_MAX 384`, `TX_SEG_MAX 32`.
- **Không bao giờ hardcode secret / Wi-Fi credential / API key trong source.**
  Đọc từ NVS (ESP32) hoặc `/data/secure/` (AOSP) lúc runtime.

---

## 6. CHƯA LÀM ĐƯỢC — việc cho conversation kế tiếp

### 6.1 🔴 CHẶN — không deploy được APK lên Pi 4

Wireless debugging trên Pi 4 đã chết; `service.adb.tcp.port` là **động** (đổi mỗi lần
bật lại). Đã quét toàn dải 1024-65535, **chỉ thấy cổng 8080 mở** — chứng tỏ app gateway
vẫn đang chạy, nhưng ADB thì không.

**Cần người dùng:** bật lại *Wireless Debugging* trên Pi 4 và cung cấp `<IP>:<PORT>` mới.

> Tôi **cố ý không** set `persist.adb.tcp.port=5555`: làm vậy sẽ mở một cổng ADB
> **không xác thực, thường trực** trên LAN của người dùng mà không được hỏi ý kiến.
> Nếu người dùng muốn thế thì phải nói rõ.

Sau khi deploy xong cần: `stop; start` (hoặc reboot) → kiểm tra `dumpsys package` như
mục 4.4 → xác nhận `BleMeshService` vẫn thấy **cả 2 node** với `location_mode = 0`.

### 6.2 🟠 Bug MỚI PHÁT HIỆN, **CHƯA SỬA** — `getLocalIpAddress()` chọn sai IP khi multi-homed

[`SmartHomeGatewayService.kt:261-277`](../SmartHomeSystem/src/com/android/smarthome/gateway/SmartHomeGatewayService.kt#L261-L277)

```kotlin
private fun getLocalIpAddress(): String? {
    val interfaces = java.net.NetworkInterface.getNetworkInterfaces()
    while (interfaces.hasMoreElements()) {
        val iface = interfaces.nextElement()
        if (iface.isLoopback || !iface.isUp) continue
        val addresses = iface.inetAddresses
        while (addresses.hasMoreElements()) {
            val addr = addresses.nextElement()
            if (!addr.isLoopbackAddress && addr is java.net.Inet4Address) {
                return addr.hostAddress          // ← IPv4 ĐẦU TIÊN trên interface ĐẦU TIÊN
            }
        }
    }
    return null
}
```

**Vấn đề:** trả về IPv4 non-loopback **đầu tiên** trên interface **bất kỳ** đang up.
`NetworkInterface.getNetworkInterfaces()` **không đảm bảo thứ tự**. Trên Pi có cả
`eth0` và `wlan0` up (hoặc có interface `usb`/`rndis`), IP sai sẽ bị **nướng vĩnh viễn
vào config provisioned của node** → node POST telemetry tới địa chỉ không tới được,
và cách duy nhất để sửa là ghép đôi lại.

Hàm cũng **không loại địa chỉ link-local** (`169.254.x.x`): `isLoopbackAddress` trả
`false` cho chúng, nên một `eth0` cắm dây nhưng không có DHCP vẫn có thể "thắng".

**Kịch bản này rất khả dĩ ở đây:** Pi đang ở `192.168.x.122` trong khi nguồn RTSP
được cấu hình là `192.168.1.150` — hai subnet khác nhau.

**Hướng sửa đề xuất** (chưa làm — cần quyết định của người dùng):
- Ưu tiên interface thật sự mang LAN mà node sẽ join (hỏi `ConnectivityManager` về
  active network thay vì duyệt `NetworkInterface`), **và/hoặc**
- Bỏ qua `169.254.0.0/16`, **và**
- Cho người vận hành **xác nhận/ghi đè** gateway IP ngay trên dialog trước khi seal —
  vì sai chỗ này là hỏng vĩnh viễn.

### 6.3 🟡 Chưa rà hết — các file còn lại

| File | Dòng | Trạng thái |
|---|---|---|
| `node_sensor_enviroment/src/wifi_manager.c` | 113 | ✅ **đã rà — SẠCH** (xem dưới) |
| `node_camera/src/wifi_manager.c` | 662 | ✅ **đã rà — SẠCH** (xem dưới) |
| `node_rfid_finger_print/src/credential_json.c` | 92 | ✅ **đã rà** — an toàn bộ nhớ, 1 phát hiện nhỏ (xem 6.3.1) |
| `SmartHomeController.kt` | 791 | ❌ chưa đọc |
| `SmartHomeApp.kt` | 2843 | ❌ chưa đọc |

**Đã kiểm tra xong: bug 1.2 KHÔNG lặp lại ở 2 node còn lại.**

Bug 1.2 gồm *hai* chỗ (struct NVS **và** cách copy vào `sta.ssid`). Tôi đã sửa cả hai
bên ACCESS, và nay đã xác minh 2 node kia vốn đã đúng sẵn:

| | `nvs.wifi_ssid` | buffer tĩnh | Kiểm tra biên | Copy vào `sta.ssid` |
|---|---|---|---|---|
| ACCESS | `[33]` *(đã sửa)* | — | `> 32` → từ chối *(đã sửa)* | `memcpy` đúng độ dài *(đã sửa)* |
| ENV | `[33]` | `s_ssid[33]` | `ssid_length > 32` → từ chối | `memcpy(.., ssid_length)` ✅ |
| CAMERA | `[33]` | `s_ssid[33]` | `ssid_length >= sizeof(s_ssid)` → từ chối | `memcpy(.., ssid_length)` ✅ |

Cả ENV lẫn camera đều dùng `strnlen` + `memcpy` đúng độ dài (không `strlcpy`), nên
không có chỗ nào ghi thêm NUL vào trường 32 octet của `esp_wifi`. Cả hai cũng chặn
password ngoài dải 8..63 đúng như firmware ACCESS. **Không cần sửa gì ở 2 node này.**

> Khác biệt vô hại đã ghi nhận: camera dùng `wifi_pass[65]` trong khi ACCESS/ENV dùng
> `[64]`. WPA2-PSK tối đa 63 ký tự nên `[64]` là đủ; `[65]` chỉ là dư một octet.

#### 6.3.1 `credential_json.c` — trường `full_hash` không ai dùng (LOW)

Rà xong: **không có lỗi tràn bộ nhớ.** `append()` clamp đúng, fail-closed, và
`api_credentials_get_handler` **có xác thực** (`http_request_authenticated`) rồi mới
dựng body; nếu document không vừa buffer thì trả 500 chứ không gửi bản cắt cụt.
Ước lượng `credential_json_max_size()` (160 B/entry RFID) đủ chỗ cho worst case
(~152 B với hash hex 64 ký tự) — sát nhưng không tràn, và có tràn thì cũng chỉ ra 500.

**Phát hiện:** entry RFID phát ra **cả `hash` (rút gọn 8 ký tự) lẫn `full_hash`
(HMAC-SHA256 đầy đủ)**, trong khi entry vân tay chỉ phát `hash` rút gọn. Sự bất đối
xứng đó là chủ ý hay sót lại thì không rõ, nhưng:

- `credential_json.h` mô tả `full_hash` là *"the exact shape the app parses"*, **nhưng
  app không hề đọc nó**: [`SmartHomeGatewayService.kt:450`](../SmartHomeSystem/src/com/android/smarthome/gateway/SmartHomeGatewayService.kt#L450)
  chỉ lấy `item.optString("hash", ...)`. `grep -rn full_hash SmartHomeSystem/` ra **0 kết quả**.
- Endpoint `/api/credentials/delete` cũng không nhận `full_hash` — nó nhận PIN.

Nghĩa là `full_hash` đưa **toàn bộ HMAC của UID thẻ RFID** lên đường truyền mà **không
có người tiêu thụ**, đồng thời ngốn ~64 byte trong ngân sách 160 byte/entry vốn đã sát.
Mức độ nghiêm trọng **thấp** vì endpoint đã có xác thực — nhưng đây là bề mặt lộ thông
tin không cần thiết.

**Tôi cố ý chưa gỡ**: bỏ một trường khỏi wire contract là thay đổi hành vi, và header
đang khai báo nó là một phần của shape. Cần người dùng quyết định giữ hay bỏ. Nếu bỏ,
nhớ sửa cả `test_credential_json.c:57` (đang assert `full_hash` tồn tại).

### 6.4 🟡 Chưa commit gì cả
`git status` đang có **120 mục thay đổi/chưa track**, trong đó có nhiều file mới quan
trọng chưa từng được commit: `QrPairingCodec.kt`, `MeshConfigSealer.kt`,
`QrProvisioningCoordinator.kt`, `GatewayIngestSecret.kt`, `QrCameraPreview.kt`,
`QrCodeScanner.kt`, `network_security_config.xml`, `deploy_aosp.sh`, và các test
tương ứng. **Nên commit sớm** — mất máy là mất hết.

### 6.5 🟡 `index.html` đã cũ
Bảng ma trận bug trong `index.html` (169K, web report dashboard ở root) **chưa phản
ánh cả 3 fix** ở mục 1. Cần cập nhật.

### 6.6 Các vấn đề đã biết, **không chặn** provisioning
- `E SmartHomeGatewayService: A valid home_id is required; cloud event upload is disabled`
  — `/data/data/com.android.smarthome` đã bị xoá nên **phải nhập lại `home_id` và cấu
  hình RTSP** trên app.
- RTSP `rtsp://192.168.1.150:554/live` **khác subnet** với thiết bị (192.168.x.x).
- Keypad MPR121 **không có mặt** (`ESP_ERR_TIMEOUT`) → đang chạy fallback Virtual Keypad.
  Đây là đường duy nhất để gõ `*010#` mở pairing trên ACCESS.
- MQ-7 **chưa calibrate**.
- Cảm biến bụi bị **safety-gate theo thiết kế**.
- BME680 pressure bị gate thành `nan` — module báo ≈1754 hPa, ngoài dải datasheet
  300–1100 hPa. Đây là **hành vi đúng**, không phải bug phần mềm.
- Log boot của ENV có ERROR I2C nack ở `0x76` — **lành tính**: driver probe `0x76`
  trước rồi mới tìm thấy BME680 ở `0x77`.

---

## 7. Trạng thái test tại thời điểm bàn giao

| Bộ test | Kết quả |
|---|---|
| Node ACCESS (`pio test -e native`) | ✅ 15/15 |
| Node ENV (`pio test -e native`) | ✅ 9/9 |
| Gateway JVM (`JUnitCore`) | ✅ `OK (103 tests)` |
| AOSP build | ✅ `#### build completed successfully (15 seconds) ####` |
| ACCESS firmware nạp + boot-verify | ✅ Đã xác nhận qua serial: vẽ QR, bật cả 2 bearer |
| ENV firmware | ⚪ Không cần nạp lại (chỉ file test đổi) |
| **End-to-end thật trên phần cứng** | ❌ **Chưa chạy** — chặn ở 6.1 |

---

## 8. Checklist cho conversation kế tiếp (theo thứ tự)

1. **Lấy `<IP>:<PORT>` ADB mới** từ người dùng → `./deploy_aosp.sh 192.168.x.122:<PORT>` → verify permission (mục 4.4).
2. **Nhập lại `home_id` + cấu hình RTSP** trên app.
3. **Chạy thử end-to-end thật:** giữ BOOT trên ACCESS 
   → node hiện QR → quét bằng tablet → nhập SSID/password
   → xem log `QrProvisioning|MeshConfigSealer` trên tablet và serial trên node
   → xác nhận node reboot, join Wi-Fi, và POST tới `<gatewayIp>:8080`.
   **Thử luôn với SSID dài đúng 32 ký tự** để nghiệm thu fix 1.2 trên phần cứng thật.
4. **Sửa `getLocalIpAddress()`** (mục 6.2) — đây là bug thật, chưa sửa.
5. Rà nốt 3 file còn lại ở 6.3 (`credential_json.c`, `SmartHomeController.kt`, `SmartHomeApp.kt`).
6. **Commit** (mục 6.4) và cập nhật `index.html` (mục 6.5).
