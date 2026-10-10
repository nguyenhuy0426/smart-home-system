# CLAUDE.md — node_camera (ESP32-CAM)

ESP32-CAM (OV2640), PlatformIO env `esp32cam` + ESP-IDF 5.3.2, sdkconfig `sdkconfig.esp32cam`. Bối cảnh chung: `../AGENTS.md`.

- Chức năng: RTSP/HTTP server (`camera_server.c`, `camera_protocol.c`), provisioning qua AP/BLE (`wifi_provisioning.c`), lưu SD (`storage_sd.c`).
- Host tests: `rm -rf /tmp/cam-t && cmake -S test -B /tmp/cam-t && cmake --build /tmp/cam-t -j8 && ctest --test-dir /tmp/cam-t --output-on-failure`.
- Thông tin xác thực RTSP/Wi-Fi nằm trong NVS, ghi bằng `tools/provision_camera_nvs.py` (nhập qua prompt, không qua argv). Các script trong `tools/` thao tác trên thiết bị thật — chỉ chạy khi được yêu cầu.
- `dependencies.lock` được commit có chủ đích (để build camera tái lập được), dù repo cha ignore lockfile.
- Gateway nhận stream qua `video/RtspFrameReceiver.kt` + `Rfc2435JpegDepacketizer.java`; đổi định dạng RTP/JPEG phải sửa cả hai phía.
