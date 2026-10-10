# CLAUDE.md — SmartHomeSystem (gateway AOSP)

Bối cảnh toàn hệ thống, giao thức mesh, lệnh build/deploy: `../AGENTS.md` (§3, §4, §6).

- App là priv-app ký `platform` (`platform_apis: true` trong `Android.bp`), build bằng Soong. `build.gradle`, `gradlew`, `app/` chỉ để IDE index — thay đổi dependency/flag build phải sửa `Android.bp`, nếu không Soong sẽ bỏ qua.
- Source build thật nằm ở bản clone `/home/huynn/aosp/source/packages/apps/SmartHomeSystem/`; rsync trước khi build, nếu không Soong dùng code cũ.
- ONNX Runtime: chỉ dùng API có trong `libs/onnxruntime-android.aar` + `jni/arm64-v8a/*.so` đi kèm. Model và ngưỡng khai trong `models/face/MODEL_MANIFEST.json`.
- Secrets đọc lúc chạy từ `/data/secure/smarthome_oauth_secrets.json` và Android Keystore; `config/smarthome_oauth_secrets.example.json` chỉ là mẫu.
- `tests/` là `java_test_host` thuần JVM: tham chiếu `android.*` trong test làm cả module ngừng biên dịch — tách logic thuần ra file riêng (mẫu `camera/QrPairingCodec.kt`).
- Callback từ thread nền vào `SmartHomeController` phải `mainHandler.post {}` (từng crash Toast).
- Sau khi sửa `AndroidManifest.xml`: giữ `neverForLocation` trên `BLUETOOTH_SCAN` và không dùng `--` trong comment XML.
