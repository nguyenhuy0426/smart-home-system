# Báo cáo audit bảo mật & hoàn thiện — node khóa cửa (2026-09-03)

> Rà soát chỉ đọc toàn bộ `node_rfid_finger_print`, sau đó là đợt vá lỗi + flash.
> Bằng chứng: **17/17 host test suites PASS**; firmware build sạch (Flash 86.2 %,
> RAM 24.8 %); flash thành công vào `/dev/serial/by-id/usb-1a86_USB_Single_Serial_<ACCESS_USB_SERIAL>-if00`
> (`Wrote ... at 0x00020000` + `Hash of data verified`); boot log HEALTHY —
> MFRC522 version 0x92, relay safe-OFF, TZM1026 READY (user_count=4), BLE Mesh
> provisioning up, không panic/reboot loop.

## 1. Kết luận

**Chưa đạt chuẩn triển khai thực tế trước đợt vá này.** Test cũ 16/16 PASS nhưng
không phủ đúng các đường đang lỗi. Đã xác minh trực tiếp trên mã nguồn:

| # | Mức | Lỗi | Trạng thái sau đợt vá |
|---|-----|-----|------------------------|
| BLE-C1 | CRITICAL | Node chấp nhận ghép nối No-OOB — QR Static OOB bị vô hiệu (`oob_type` không set) | **ĐÃ VÁ** — `oob_type = BIT(0)|BIT(1)` ép Static OOB |
| NET-C1 | CRITICAL | Mọi phím PIN in ra serial log (vô hiệu PBKDF2 store) | **ĐÃ VÁ** — log không còn chứa ký tự |
| CRY-C1 | CRITICAL | Master PIN truyền cleartext qua HTTP cổng 80 | **Chưa** — cần HTTPS/gateway phối hợp (mục 3) |
| PLAT-C1 | CRITICAL | Secure Boot + Flash/NVS Encryption đều OFF | **Chưa** — là việc factory provisioning, không phải code |
| BLE-C2 | CRITICAL | Mở khóa qua mesh chỉ cần AppKey, không dedupe | **VÁ một phần** — mọi lệnh remote giờ đi qua dedupe; UNLOCK thành xung 5 s |
| CRY-H4 | HIGH | Remote UNLOCK giữ relay HELD vô thời hạn | **ĐÃ VÁ** — hold+release ngay + max-hold 30 s trong relay_policy |
| M2 | MED | PIN cửa đúng nhưng cửa không mở (log vẫn GRANTED) | **CHƯA VÁ trong đợt này — đã vá ở đợt rà soát thứ hai**, xem mục 6 |
| CRY-H2 | HIGH | Nonce >32 ký tự bị cắt cụt → replay detection tắt ngầm | **ĐÃ VÁ** — từ chối nonce >32, có test |
| CRY-M3 | MED | Ring replay đuổi nonce sống khi còn slot trống | **ĐÃ VÁ** — free-slot ưu tiên, có test |
| CRY-M6 | MED | `app_config_t` (chứa auth_key, wifi_pass) không zeroize | **ĐÃ VÁ** — secure_clear trước return |
| FP root cause | CRITICAL (chức năng) | `count+1` cấp ID trùng → rollback xóa template của người khác → "nhận lúc đầu, sau đó mất" | **ĐÃ VÁ** — bitmap NVS `fp_ids` (`fp_id_alloc.c`), seed từ module count, mark trước enroll, release khi rollback/delete |
| FP-H1 | HIGH | HTTP delete đoán ID = index+1, gọi UART trên HTTP task | **ĐÃ VÁ** — bắt buộc `id` (1..4095), module delete chuyển qua fingerprint_task |
| GPIO5 | Feature | Đăng ký vân tay bí mật | **ĐÃ LÀM** — giữ 3 s trên GPIO5 (active-high, pull-down), không OLED/mesh/gateway, log ở DEBUG |

## 2. Chi tiết kỹ thuật đáng chú ý

- **fp_id_alloc**: bitmap 4096 bit lưu 1 blob NVS namespace `fp_ids` (byte 0 =
  cờ seeded). `seed_from_count()` chạy một lần khi TZM1026 READY — đánh dấu
  1..count là đã dùng (chỉ có thể dư, không thể thiếu). `id_mark` thành công
  **trước** lệnh 0x01; thất bại persist → hủy enroll. Rollback/delete đều
  release. 9 test host phủ vòng đời + hướng fail-closed.
- **relay_policy max-hold**: `held_at_us`neo ở thời điểm OFF→HELD; re-HOLD không
  refresh deadline; tick cưỡng OFF sau 30 s bất kể đường vào. Không phá test cũ
  (longest existing hold ~16.5 s).
- **GPIO5**: chân strapping-an toàn trên S3; FSM chống dội đã có sẵn
  (`fingerprint_button.c`, giữ 3 s, one-shot, chặn boot-held) giờ mới được đấu.
  Cảnh báo: nếu nút đi dây ra mặt ngoài cửa thì "bí mật" chỉ là che giấu —
  khuyến nghị đi dây mặt trong, hoặc kết hợp master PIN.

## 3. Chưa xử lý — cần quyết định/phối hợp

1. **CRY-C1 (HTTPS)**: bật `esp_https_server` cần thêm ~10-15 % flash (đang
   86.2 %) → phải lập kế hoạch phân vùng trước. Ngoài ra cần cert provisioning.
2. **PLAT-C1 (flash encryption + secure boot + NVS encryption)**: là quy trình
   factory provisioning, không phải thay đổi code; làm sai có thể brick.
3. **CRY-H3/BLE-H2 (lệnh remote đặc quyền không master PIN)**: chặn đúng đắn
   đòi hỏi thay đổi giao thức gateway+node đồng thời (kèm PIN proof trong
   request) — không thể vá một phía mà không phá dashboard hiện hành.
4. **CRY-H1 (replay: NTP không xác thực + ring nonce chỉ trong RAM)**: cần
   persist nonce/high-water vào NVS + NTS — thay đổi thiết kế.
5. **BLE-H3 (node_id 16 vs 63 ký tự)**: phải sửa cả `MeshConfigSealer.kt` phía
   gateway; audit phía gateway chưa chạy trong đợt này (nonce GCM uniqueness
   cũng cần audit Kotlin vì node không bao giờ gọi `prov_seal_create`).
6. **Vân tay — cần bằng chứng vật lý tiếp theo**: dump FP_DIAG (`*008#`) từ
   thiết bị lỗi để phân biệt NO_MATCH thật vs Q3=0x83 vs mất khóa HMAC; hỏi
   vendor về lệnh đặt ngưỡng (không có trong 9 byte lệnh firmware đang biết);
   xác nhận 0x0D có hoạt động trên revision này không.

## 4. Verify sau flash (đã chạy)

- Boot: MFRC522 0x92 · relay safe-OFF · TZM1026 READY (user_count=4) · BLE up ·
  `main_task: Returned from app_main()` không lỗi.
- Lưu ý: log ghi `NVS unprovisioned; awaiting secure QR provisioning` — node
  này cần ghép nối lại qua QR (không do flash gây ra; flash chỉ ghi app
  partition 0x20000). Lần ghép nối tới sẽ chạy qua Static OOB bắt buộc —
  gateway đã provision Static OOB nên tương thích; nếu gateway cũ từng ghép
  No-OOB thì sẽ bị từ chối (đúng thiết kế).

## 5. Danh sách file thay đổi

- Mới: `src/fp_id_alloc.c`, `include/fp_id_alloc.h`, `test/test_fp_id_alloc.c`
- Sửa: `src/main.c` (GPIO5, silent enroll, delete API, keypad log, UNLOCK
  bounded, dedupe toàn bộ, wiring allocator), `include/board_pins.h`,
  `src/ble_mesh_handler.c` (oob_type), `src/http_auth.c` + `include/http_auth.h`
  (nonce 8..32, eviction), `src/access_control_pipeline.c` (zeroize),
  `src/relay_policy.c` + `include/relay_policy.h` (max-hold),
  `src/fingerprint_maintenance.c` + `include/fingerprint_maintenance.h`
  (id_mark/id_release hooks), `test/test_fingerprint_maintenance.c`,
  `test/test_http_auth.c`, `test/test_rfid_session.c`, `test/CMakeLists.txt`,
  `docs/HARDWARE_RUNTIME.md`.

## 6. Đợt rà soát thứ hai (cùng ngày) — M2 vẫn còn, và 4 lỗi khác

Đợt rà soát thứ hai đọc lại toàn bộ `src/` sau khi commit `57923b9` đã vào
`main`. Kết quả: **M2 chưa hề được vá** — bảng ở mục 1 ghi sai trạng thái. Các
lỗi dưới đây đã được vá trong đợt này.

### 6.1 M2 — PIN cửa đúng vẫn không mở cửa (nghiêm trọng về chức năng)

`handle_keypad_submission()` (`src/main.c`) gọi thẳng
`relay_release_after_5000_ms()` mà **không** gọi
`relay_hold_on_while_card_present()` trước. Trong `relay_policy.c`, lệnh
`RELAY_POLICY_COMMAND_RELEASE_AFTER_DELAY` chỉ có tác dụng khi policy đang ở
trạng thái `RELAY_POLICY_HELD`:

```c
case RELAY_POLICY_COMMAND_RELEASE_AFTER_DELAY:
    if (policy->mode == RELAY_POLICY_HELD) { ... }
    return RELAY_POLICY_TRANSITION_NONE;
```

Từ trạng thái `OFF` lệnh này là no-op, nhưng `relay_release_after_5000_ms()`
vẫn trả `RELAY_REQUEST_ACCEPTED` (nó chỉ báo việc gửi queue thành công). Hệ
quả: log in `relay_commanded=1`, `record_access_attempt()` ghi
`ACCESS_RESULT_GRANTED` với `unlock_commanded=true`, gateway/app hiển thị "đã
mở", **nhưng chân GPIO relay không bao giờ được kích**. Đây chính xác là triệu
chứng M2 mà mục 1 tuyên bố đã vá.

Ba đường mở khóa còn lại (phiên RFID, vân tay, UNLOCK từ xa) đều làm đúng mẫu
HOLD → RELEASE, nên chỉ đường PIN bàn phím bị lỗi.

**Vá**: dùng đúng mẫu hold + release như đường UNLOCK từ xa; nếu một trong hai
lệnh thất bại thì `relay_force_off()` và ghi `ACCESS_RESULT_SENSOR_ERROR` thay
vì báo GRANTED sai sự thật.

**Test hồi quy**: `test_release_without_hold_never_energizes_relay()` trong
`test/test_rfid_session.c` khẳng định RELEASE từ `OFF` không bật relay và không
hẹn deadline nào, còn HOLD → RELEASE thì tạo đúng xung có giới hạn.

### 6.2 Đọc/ghi `s_credential_store` không giữ mutex trong HTTP handler

`api_credentials_get_handler()` gọi `credential_json_build()` và
`api_credentials_delete_handler()` kiểm tra `rfid_count` rồi xóa theo index —
cả hai đều **không** lấy `credential_lock()`, trong khi `access_ui_task` và
`fingerprint_task` sửa allowlist song song. `delete_hash_entry()` chép entry
cuối đè lên entry bị xóa **rồi mới** giảm count, nên một lần đọc không khóa có
thể serialize ra danh sách trùng lặp, và bound-check theo index có thể lỗi thời
trước khi lệnh xóa chạy. **Vá**: cả hai đường đi vào cùng mutex; bound-check và
lệnh xóa nằm trong cùng một critical section.

### 6.3 `*003#` / `*004#` / `*006#` từ xa báo thành công mà không làm gì

Trong `execute_virtual_command()`, ba lệnh đổi PIN cửa / PIN master / PIN khách
chỉ vẽ banner OLED rồi `publish_keypad_result(GRANTED)`. Chúng **không** khởi
động luồng nhiều bước của `pin_policy` (hỏi master PIN → PIN mới → nhập lại).
Người vận hành làm theo hướng dẫn trên màn hình sẽ gửi tiếp dãy số; dãy số đó
rơi vào `virtual_keypad_feed_string()` và tới một `pin_policy` đang IDLE, nên
được xác thực như **PIN cửa thường** → tính là nhập sai. Năm lần là khóa slot
cửa tối thiểu 60 s (`PIN_FAILURES_BEFORE_LOCK`). **Vá**: bỏ ba nhánh chặn này
để lệnh đi thẳng vào `virtual_keypad_feed_string()` và chạy đúng state machine
mà bàn phím vật lý dùng.

### 6.4 `*007#` bỏ qua kết quả ghi NVS

`pin_store_set_door_enabled()` trả `false` khi `nvs_open`/`nvs_commit` hỏng,
nhưng giá trị trả về bị bỏ; OLED và log vẫn báo đã đổi. **Vá**: thất bại →
DENIED + banner "Khong luu duoc".

### 6.5 Hàm chết `startup_bootstrap_hold_completed()`

Không có nơi nào gọi; thân hàm chỉ `(void)s_enroll_button_ready; return false;`.
Đã xóa.

### 6.6 Chưa xử lý (ghi nhận, không vá trong đợt này)

- `httpd_req_recv()` được gọi đúng một lần với `sizeof(buf) - 1`. Thân request
  dài hơn buffer, hoặc TCP trả về từng phần, sẽ làm HMAC không khớp → 403. Đây
  là hướng fail-closed nên không phải lỗ hổng, nhưng request hợp lệ có thể bị
  từ chối ngẫu nhiên; cần vòng lặp recv nếu thân request lớn dần.
- `*000#`/`*001#`/`*002#`/`*005#` từ xa vẫn thực thi mà không đòi master PIN
  (đã ghi ở mục 3.3 — cần đổi giao thức hai phía).

### 6.7 Bằng chứng

- Host tests: **17/17 PASS** (`ctest --test-dir /tmp/node-rfid-access-tests`).
- Firmware build sạch, không warning: RAM 24.8 % (81 216 B), Flash 86.2 %
  (1 808 580 B).
- Chưa flash lên bo trong đợt này.

### 6.8 File thay đổi trong đợt này

- `src/main.c` — M2, mutex credential store, `*003#/*004#/*006#`, `*007#`, xóa
  hàm chết.
- `test/test_rfid_session.c` — test hồi quy `test_release_without_hold_never_energizes_relay()`.
- `docs/SECURITY_AUDIT_2026-09-03.md` — sửa trạng thái M2 và bổ sung mục 6.

## 7. Đợt rà soát thứ ba — truy tìm lỗ hổng bảo mật toàn bộ source

Phạm vi: đọc lại ~30 module (toàn bộ `src/`), tập trung vào mọi đường dữ liệu
đến từ bên ngoài (BLE Mesh, HTTP, UART TZM1026, SPI MFRC522, I²C MPR121, QR,
NVS blob) và toàn bộ mã mật mã.

### 7.1 Không tìm thấy lỗi bộ nhớ

Không có `strcpy`/`strcat`/`sprintf`/`gets`/`alloca` ở bất kỳ đâu. Mọi parser
đầu vào đều chặn độ dài và fail-closed:

| Đường vào | Ràng buộc đã kiểm chứng |
|---|---|
| `prov_seal_open()` + `provisioning_parse_config()` | AES-256-GCM xác thực trước khi parse; `plaintext_buf[256]` truyền kèm sizeof |
| `prov_qr` Base32 | kiểm tra bit thừa canonical, giới hạn độ dài từng trường |
| `tzm1026_protocol` | khung 8 byte, marker [0]/[7], XOR checksum, resync giữ marker |
| `mfrc522` | `fifo_level > rx_capacity` bị từ chối; BCC + SAK + độ dài UID 4/7/10 |
| `rfid_session_observe_uid()` | `uid_length` phải là 4/7/10 trước `memcpy` |
| `fp_diag_log_deserialize()` | magic + version + capacity + `count`/`head` kiểm tra trước khi ghi |
| `display_ssd1306` | `set_pixel()` chặn biên; `draw_char()` kẹp `c` về `'?'` trước khi tra bảng font |
| `keypad_input` / `pin_policy` | buffer `MAX_DIGITS + 1`, `secure_clear()` sau mỗi phiên |

Mật mã đúng: HKDF-SHA256 → AES-256-GCM (prov_seal), PBKDF2-HMAC-SHA256 20 000
vòng (PIN), HMAC-SHA256 khóa 32 byte (allowlist thẻ + auth HTTP), so sánh
hằng thời gian, zeroize trên mọi nhánh lỗi.

### 7.2 Đã vá trong đợt này

- **`src/ble_mesh_handler.c` — PIN bị ghi nguyên văn ra log.** Nhánh
  `KEYPAD_CMD` in `cmd_buf` bằng `ESP_LOGI`. Frame keypad từ gateway giống hệt
  frame bàn phím vật lý, nên một `*12345678#` (master PIN) rơi thẳng vào console
  serial và vào mọi log gateway thu thập. Nay chỉ log độ dài + dạng khung.
- **`src/ble_mesh_handler.c` — `RELAY_CTRL` deref `msg[0]` không kiểm tra.**
  Access layer của ESP-IDF đang ép `min_len = 1` nên chưa khai thác được, nhưng
  một lần sửa bảng opcode là đủ để payload rỗng panic node (reset cửa từ xa).
  Thêm guard NULL/length.
- **`src/main.c` — hash credential đầy đủ bị in ra log.** `hash` là **đúng**
  giá trị lưu trong allowlist; ai đọc được log là có sẵn một entry để chèn. Nay
  chỉ in 12 ký tự đầu.
- **`src/main.c` — lệnh quá dài báo thành công mà không chạy.**
  `command_dedupe_accept()` trả `false` cho cả "trùng lặp" lẫn "không hợp lệ",
  còn caller ánh xạ `false` → `return true`. Nay kiểm tra độ dài trước, nên
  `false` từ bộ lọc chỉ còn nghĩa duy nhất là trùng lặp.
- **`src/ble_mesh_handler.c` — `KEYPAD_ALT` (0x0A) định nghĩa nhưng không đăng
  ký** trong `vnd_op[]`. Alias này khiến opcode trông như đã xử lý trong khi
  stack im lặng loại bỏ. Opcode được giữ "reserved" ở cả hai phía nên đã xóa
  alias thay vì đăng ký handler.

### 7.3 Rủi ro lớn nhất còn lại — CẦN QUYẾT ĐỊNH CỦA NGƯỜI DÙNG

`sdkconfig.esp32-s3-devkitc-1` hiện tại:

```
# CONFIG_SECURE_BOOT is not set
# CONFIG_SECURE_FLASH_ENC_ENABLED is not set
# CONFIG_NVS_ENCRYPTION is not set
CONFIG_SECURE_ROM_DL_MODE_ENABLED=y
```

Hệ quả: mật khẩu Wi-Fi, `auth_key` HTTP, khóa HMAC của allowlist và các verifier
PBKDF2 của PIN đều nằm **plaintext trên flash SPI 8 MB**. Ai chạm được vào bo
vài phút có thể `esptool read_flash` lấy toàn bộ, hoặc nạp firmware tùy ý.
Đây là lỗ hổng nghiêm trọng nhất của thiết kế hiện tại và **không thể vá bằng
code** — phải bật flash encryption + secure boot v2 (+ NVS encryption).

**Không tự bật trong đợt này**: bật các tùy chọn này ghi eFuse **vĩnh viễn**,
không thể hoàn tác, và làm hỏng quy trình nạp firmware hiện tại nếu chưa chuẩn
bị khóa ký. Cần người dùng xác nhận trước.

### 7.4 Bằng chứng

- Host tests: **17/17 PASS**.
- Firmware build sạch, không warning: RAM 24.8 % (81 216 B), Flash 86.3 %
  (1 808 908 B).
- Chưa flash lên bo trong đợt này.
