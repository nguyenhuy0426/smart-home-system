# CLAUDE.md — node_rfid_finger_print (Access node)

ESP32-S3, PlatformIO + ESP-IDF 5.3.2, node id `NODE-ACCESS-01`. Bối cảnh chung: `../AGENTS.md`.

- Ngoại vi: MFRC522 (RFID), TZM1026 (vân tay), MPR121 (keypad), relay cửa, SSD1306. Sơ đồ chân chỉ sửa trong `include/board_pins.h`.
- Host tests: `rm -rf /tmp/access-t && cmake -S test -B /tmp/access-t && cmake --build /tmp/access-t -j8 && ctest --test-dir /tmp/access-t --output-on-failure`.
- Flash (chỉ khi được yêu cầu): `--upload-port /dev/serial/by-id/usb-1a86_USB_Single_Serial_<ACCESS_USB_SERIAL>-if00`. Boot log đúng board có `MFRC522: detected version=0x92`. Giữ hook `scripts/fix_espidf_upload_offset.py` (ép app về `0x20000`, nếu không board chạy firmware cũ).
- Relay phải về OFF trên mọi lỗi khởi tạo. Không log giá trị PIN, UID gốc hay hash credential (đã từng rò qua log và phải sửa).
- `include/mesh_vendor_opcodes.h` phải giống hệt bản ở `node_sensor_enviroment` và mirror `MeshVendorCodec.java`.
