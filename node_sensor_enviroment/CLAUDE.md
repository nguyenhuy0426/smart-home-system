# CLAUDE.md — node_sensor_enviroment (Environment node)

ESP32-S3, PlatformIO + ESP-IDF 5.3.2, node id `NODE-ENV-01`. Bối cảnh chung: `../AGENTS.md`.

- Cảm biến: BME680 (I2C 0x77), MQ-7, GP2Y1010AU0F; màn hình ST7789. DHT22 đã bị gỡ — trường `"dht22"` trong JSON chỉ để tương thích schema v1.
- Host tests: `rm -rf /tmp/env-t && cmake -S test -B /tmp/env-t && cmake --build /tmp/env-t -j8 && ctest --test-dir /tmp/env-t --output-on-failure`.
- Flash (chỉ khi được yêu cầu): `--upload-port /dev/serial/by-id/usb-1a86_USB_Single_Serial_<ENV_USB_SERIAL>-if00`. Boot log đúng board có `BME680_I2C: detected address=0x77`. Giữ `board_upload.offset_address = 0x20000` + `fix_app_upload_offset.py` trong `platformio.ini`.
- MQ-7 chưa calibration và GP2Y1010 khi `BOARD_GP2Y1010_ADC_SAFETY_VERIFIED=0` xuất `nan`/`disarmed` — đúng thiết kế fail-closed. Chỉ bật cờ sau khi đã xác minh mạch chia áp 5 V trên phần cứng.
- ST7789 cần kéo chân RES khi init, nếu không màn hình trắng dù log báo ready.
- `include/mesh_vendor_opcodes.h` phải giống hệt bản ở `node_rfid_finger_print`.
