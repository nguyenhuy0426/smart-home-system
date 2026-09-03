# Báo cáo audit bảo mật & hoàn thiện — node khóa cửa (2026-09-03)

> Rà soát chỉ đọc toàn bộ `node_rfid_finger_print`, sau đó là đợt vá lỗi + flash.
> Bằng chứng: **17/17 host test suites PASS**; firmware build sạch (Flash 86.2 %,
> RAM 24.8 %); flash thành công vào `/dev/serial/by-id/usb-1a86_USB_Single_Serial_5B8E060942-if00`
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
| M2 | MED | PIN cửa đúng nhưng cửa không mở (log vẫn GRANTED) | **ĐÃ VÁ** — cùng mẫu hold+release |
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
