# 🛠️ Hướng Dẫn Chi Tiết Biên Dịch & Nạp Code Toàn Hệ Thống (Build & Flash Manual)

Tài liệu này hướng dẫn chi tiết quy trình cấu hình môi trường, biên dịch và nạp firmware/software cho toàn bộ các thành phần trong hệ thống: **AOSP Android 15 Gateway (Raspberry Pi 4)**, **Node Điều Khiển Ra Vào (Access Control Node)**, và **Node Cảm Biến Môi Trường (Environment Sensor Node)**.

---

## 1. Gateway AOSP Android 15 (Raspberry Pi 4 Model B)

Ứng dụng Gateway `SmartHomeSystem` là một **Android Privileged System App** (`/system/priv-app/SmartHomeSystem/`) được tích hợp trực tiếp vào cây nguồn AOSP Android 15.

### 1.1. Cấu hình Môi trường AOSP
- **Hệ điều hành Host:** Ubuntu 22.04 LTS / 24.04 LTS (x86_64).
- **Cây nguồn AOSP:** `/home/huynn/aosp/source` (nhánh `android-15.0.0_r...` KonstaKANG `aosp_rpi4`).
- **Thư mục mã nguồn App:** `/home/huynn/aosp/source/packages/apps/SmartHomeSystem`.

### 1.2. Quy trình Đồng bộ Mã nguồn
Trước khi build, đồng bộ các thay đổi mới nhất từ repository làm việc vào cây nguồn AOSP:
```bash
rsync -av --exclude='.git' --exclude='out' --exclude='.gradle' --exclude='app/build'   /home/huynn/smart_home/SmartHomeSystem/   /home/huynn/aosp/source/packages/apps/SmartHomeSystem/
```

### 1.3. Lệnh Biên Dịch (Soong Build System)
Sử dụng script biên dịch tối ưu hóa tài nguyên RAM:
```bash
cd /home/huynn/aosp/source

# Thiết lập biến môi trường AOSP
source build/envsetup.sh
# BẮT BUỘC khớp release config của image đang chạy trên thiết bị.
# Kiểm tra trước: adb shell getprop ro.build.id  ->  BP1A.250505.005
#
# KHÔNG dùng aosp_rpi4-trunk_staging-userdebug. COMMON_LUNCH_CHOICES trong
# device/brcm/rpi4/AndroidProducts.mk chỉ là menu gợi ý của lệnh `lunch`, không
# phải whitelist; bp1a là TARGET_RELEASE hợp lệ
# (build/release/release_configs/bp1a.textproto).
#
# trunk_staging để SDK ở trạng thái CHƯA finalize -> APK khai báo codename
# "Baklava" -> PackageManager của thiết bị (release platform) từ chối khi scan:
#   Failed to parse /system/priv-app/SmartHomeSystem:
#     Requires development platform Baklava but this is a release platform.
#   System package com.android.smarthome no longer exists; its data will be wiped
# Lỗi này rất khó thấy: push APK vẫn OK, am start vẫn chạy, nhưng sau lần
# reboot kế tiếp package biến mất khỏi `pm list packages` VÀ mất luôn /data.
lunch aosp_rpi4-bp1a-userdebug

# device/brcm/rpi4/aosp_rpi4.mk liệt kê com.android.ranging trong
# PRODUCT_PACKAGES nhưng cây nguồn không có module đó, nên thiếu cờ này
# ckati sẽ dừng ngay ở bước product config:
#   "includes non-existent modules in PRODUCT_PACKAGES"
ALLOW_MISSING_DEPENDENCIES=true m SmartHomeSystem

# Hoặc dùng script (đã được sửa để dùng đúng combo + cờ ở trên):
systemd-run --user --scope -p ManagedOOMMemoryPressure=auto -p ManagedOOMSwap=auto \
  bash scripts/build_smarthome.sh SmartHomeSystem
```

> ⚠️ **Chỉ một tiến trình Soong chạy được cùng lúc.** Nó giữ `out/.lock`; lệnh `m` thứ hai
> sẽ báo `Tried to lock out/.lock, but timed out polling every 1s until 10s`. Đây là thông
> báo xếp hàng, không phải lỗi build — kiểm tra bằng
> `fuser -v /home/huynn/aosp/source/out/.lock` rồi chờ build đang chạy kết thúc.

> 📌 **Mã nguồn phải được rsync sang cây AOSP trước khi build** (mục 1.2).
> `packages/apps/SmartHomeSystem/` là một bản sao thật sự, không phải symlink — sửa trong
> `/home/huynn/smart_home/SmartHomeSystem/` mà quên rsync thì Soong vẫn build bản cũ.

*Các file đầu ra sau khi biên dịch thành công:*
- `out/target/product/rpi4/system/priv-app/SmartHomeSystem/SmartHomeSystem.apk`
- `out/target/product/rpi4/system/priv-app/SmartHomeSystem/oat/arm64/SmartHomeSystem.odex`
- `out/target/product/rpi4/system/priv-app/SmartHomeSystem/oat/arm64/SmartHomeSystem.vdex`

### 1.4. Quy trình Nạp Ứng Dụng vào Raspberry Pi 4

#### Cách 1: Nạp qua Wi-Fi ADB (Khuyên dùng khi cùng mạng LAN)
1. Đảm bảo Raspberry Pi 4 và máy tính kết nối chung mạng Wi-Fi.
2. Bật tính năng **Wireless Debugging** trong mục *Developer Options* trên Android 15.
3. Chạy script nạp tự động (thay `<RPI4_IP>` bằng IP của Raspberry Pi):
```bash
cd /home/huynn/aosp/source
bash scripts/install_smarthome.sh <RPI4_IP>
# Ví dụ: bash scripts/install_smarthome.sh 192.168.x.122
```

> ⚠️ **Chép APK vào `/system/priv-app/` chưa đủ để app mới có hiệu lực.**
> `PackageManagerService` chỉ quét lại `/system/priv-app` khi framework khởi động, nên
> sau khi push xong, `dumpsys package com.android.smarthome` vẫn hiển thị bản phân tích
> **cũ** (ví dụ vẫn còn `ACCESS_FINE_LOCATION` dù manifest mới đã gỡ). Bắt buộc phải:
>
> ```bash
> adb -s <IP:PORT> shell "su 0 sh -c 'stop; start'"   # hoặc reboot hẳn
> ```
>
> Sau đó kiểm chứng bằng:
>
> ```bash
> adb -s <IP:PORT> shell "dumpsys package com.android.smarthome | \
>     sed -n '/requested permissions/,/install permissions/p'"
> ```
>
> ⚠️ **`stop; start` (và reboot) làm rớt Wireless Debugging.** `system_server` cấp phát
> cổng ADB không dây động (`getprop service.adb.tcp.port`) và cổng đó **không** sống sót
> qua lần khởi động lại framework — máy vẫn ping được nhưng mọi cổng đều
> `Connection refused`. Phải vào lại *Developer Options → Wireless debugging* trên Pi 4
> để bật lại và đọc **cổng mới**, rồi `adb connect <IP>:<CỔNG_MỚI>`. Nếu nạp qua cáp USB
> (Cách 2) thì không gặp vấn đề này.

#### Cách 2: Nạp qua Cáp USB (ADB Cable)
1. Cắm cáp USB nối từ máy tính vào cổng Type-C / USB của Raspberry Pi 4.
2. Chạy lệnh:
```bash
adb root
adb remount
adb push /home/huynn/aosp/source/out/target/product/rpi4/system/priv-app/SmartHomeSystem/ /system/priv-app/
adb shell am force-stop com.android.smarthome
adb shell am start -n com.android.smarthome/.gateway.ui.DashboardActivity --ez preview_mode true
```

#### Cách 3: Nạp trực tiếp vào Thẻ nhớ SD / SSD NVMe
Nếu không có kết nối ADB:
1. Tắt Raspberry Pi 4, cắm thẻ nhớ SD / ổ cứng vào máy tính.
2. Mount phân vùng `system` của thẻ nhớ:
```bash
sudo cp -r /home/huynn/aosp/source/out/target/product/rpi4/system/priv-app/SmartHomeSystem/* /media/user/system/priv-app/SmartHomeSystem/
sync
sudo umount /media/user/system
```
3. Cắm lại thẻ nhớ vào Raspberry Pi 4 và khởi động lại.

---

## 2. Node Điều Khiển Ra Vào (Access Control Node - `node_rfid_finger_print`)

Firmware chạy trên **ESP32-S3** điều khiển:
- Đầu đọc RFID **MFRC522** (SPI).
- Cảm biến vân tay quang học **TZM1026** (UART).
- Bàn phím cảm ứng điện dung **MPR121** (I2C).
- Màn hình hiển thị trạng thái **SSD1306** 0.96" (I2C).
- Relay kích hoạt chốt khóa cửa điện tử.

### 2.1. Cài đặt PlatformIO & Driver
- Cài đặt PlatformIO Core: `pip install -U platformio`.
- Đảm bảo quyền truy cập cổng USB: `sudo usermod -a -G dialout $USER`.

### 2.2. Biên Dịch & Nạp Code
```bash
cd /home/huynn/smart_home/node_rfid_finger_print

# 1. Biên dịch firmware
~/.platformio/penv/bin/pio run

# 2. Cắm cáp USB và nạp. KHÔNG dùng /dev/ttyACM0 hay /dev/ttyACM1: thứ tự
#    enumerate của hai board KHÔNG ổn định giữa các lần cắm/khởi động, và nạp
#    nhầm board là lỗi im lặng (cả hai image đều boot, chỉ là không thấy
#    ngoại vi nào). Luôn dùng USB serial cố định:
ls -l /dev/serial/by-id/
#    ACCESS = usb-1a86_USB_Single_Serial_<ACCESS_USB_SERIAL>
#    ENV    = usb-1a86_USB_Single_Serial_<ENV_USB_SERIAL>
~/.platformio/penv/bin/pio run -t upload \
  --upload-port /dev/serial/by-id/usb-1a86_USB_Single_Serial_<ACCESS_USB_SERIAL>-if00

# 3. Mở Serial Monitor theo dõi log xác thực và BLE Mesh:
~/.platformio/penv/bin/pio device monitor -b 115200 \
  --port /dev/serial/by-id/usb-1a86_USB_Single_Serial_<ACCESS_USB_SERIAL>-if00
```

> 🧭 Dùng `~/.platformio/penv/bin/pio`. Lệnh `pio` trên `PATH` (từ gói hệ thống) trỏ tới
> một Python khác và sẽ lỗi với project này.
>
> 📍 Nạp thành công phải kết thúc bằng `Wrote … at 0x00020000` và `Hash of data verified.`.
> Builder `espressif32` tự suy ra offset `0x210000` (khe `ota_0`) trong khi bootloader boot
> phân vùng `factory` tại `0x20000`; hook `extra_scripts = post:scripts/fix_espidf_upload_offset.py`
> trong `platformio.ini` sửa lại offset. **Không được gỡ hook này** — nếu gỡ, lệnh nạp vẫn
> báo thành công nhưng board tiếp tục chạy firmware cũ.

### 2.3. Chạy Bộ Kiểm Thử (Unit Tests)
Host tests dùng **CMake + CTest** (project không có `[env:native]`, nên `pio test -e native`
không chạy được):
```bash
cd /home/huynn/smart_home/node_rfid_finger_print
rm -rf /tmp/access-node-tests
cmake -S test -B /tmp/access-node-tests
cmake --build /tmp/access-node-tests -j8
ctest --test-dir /tmp/access-node-tests --output-on-failure   # kỳ vọng: 15/15 passed
```

---

## 3. Node Cảm Biến Môi Trường (Environment Sensor Node - `node_sensor_enviroment`)

Firmware chạy trên **ESP32-S3** điều khiển:
- Cảm biến khí hậu & chất lượng khí **BME680** (I2C, SDA `GPIO8` / SCL `GPIO9`).
- Cảm biến nồng độ khí CO **MQ-7** (AO → `GPIO2` / ADC1_CH1; breakout chỉ có VCC/GND/AO,
  **không** có chân điều khiển heater từ MCU).
- Cảm biến bụi mịn **GP2Y1014AU0F** (LED `GPIO4` active-low, Vo `GPIO5` / ADC1_CH4).
- Màn hình màu **ST7789** IPS 240x240 (SPI2, **mode 3**, module không có chân CS).

> ⚠️ **DHT22 đã bị gỡ bỏ vĩnh viễn.** Telemetry vẫn phát trường `"dht22"` và
> `"fusionStatus":"unsupported_dht22_removed"` chỉ để tương thích schema v1 — trường này
> không mang giá trị đo nào.

### 3.1. Biên Dịch & Nạp Code
```bash
cd /home/huynn/smart_home/node_sensor_enviroment

# 0. Host tests (không cần phần cứng)
rm -rf /tmp/environment-node-tests
cmake -S test -B /tmp/environment-node-tests
cmake --build /tmp/environment-node-tests -j8
ctest --test-dir /tmp/environment-node-tests --output-on-failure   # kỳ vọng: 9/9 passed

# 1. Biên dịch firmware
~/.platformio/penv/bin/pio run

# 2. Nạp code vào ESP32-S3 qua USB serial cố định (KHÔNG dùng /dev/ttyACM*):
~/.platformio/penv/bin/pio run -t upload \
  --upload-port /dev/serial/by-id/usb-1a86_USB_Single_Serial_<ENV_USB_SERIAL>-if00

# 3. Theo dõi chu kỳ lấy mẫu và truyền dữ liệu BLE Mesh:
~/.platformio/penv/bin/pio device monitor -b 115200 \
  --port /dev/serial/by-id/usb-1a86_USB_Single_Serial_<ENV_USB_SERIAL>-if00
```

> 📍 Node ENV cố định offset bằng `board_upload.offset_address = 0x20000` cộng với
> `extra_scripts = post:fix_app_upload_offset.py` trong `platformio.ini`.

---

## 3bis. Điều Kiện Bắt Buộc Để Ghép Nối QR (BLE Mesh Provisioning)

Quét được mã QR là chưa đủ. Gateway chỉ **nhìn thấy** node khi cả hai điều kiện sau
đúng — nếu thiếu một trong hai thì cửa sổ ghép nối 120 s sẽ hết hạn mà **không có bất
kỳ log lỗi nào ở cả hai phía**.

### 3bis.1. Firmware phải bật PB-GATT

```bash
grep CONFIG_BLE_MESH_PB_GATT node_rfid_finger_print/sdkconfig.defaults \
                             node_sensor_enviroment/sdkconfig.defaults
# BẮT BUỘC: CONFIG_BLE_MESH_PB_GATT=y
```

App AOSP provision qua Nordic Android Mesh SDK — đây là provisioner **chỉ hỗ trợ
PB-GATT/Proxy**. `BleMeshService.startScanning()` lọc theo Mesh Provisioning Service
`0x1827` và Mesh Proxy Service `0x1828`; `NordicMeshController.acceptScanResult()` đọc
device UUID 16 byte từ *service data* của `0x1827`.

Nếu chỉ bật PB-ADV, node chỉ phát *Unprovisioned Device Beacon* (AD type `0x2B`) —
gói này **không chứa** 16-bit service UUID nào, nên `ScanFilter` không bao giờ khớp.
Điều tệ nhất là firmware vẫn log như bình thường:

```
I BLE_MESH_HANDLER: enabling provisioning bearers PB-ADV=1 PB-GATT=1
I BLE_MESH_HANDLER: provisioning enable complete error=0 ready=1
```

vì `esp_ble_mesh_node_prov_enable()` tự loại bỏ bearer mà build không hỗ trợ rồi vẫn
trả `ESP_OK`. Nay `src/ble_mesh_handler.c` của cả hai node có `#error` chặn build nếu
`CONFIG_BLE_MESH_PB_GATT` bị tắt.

Kiểm chứng từ máy Linux (cần `bleak`), node phải hiện `0x1827` kèm device UUID:

```
('3C:0F:02:xx:xx:xx', 'NODE-ENV-01',    -46, ['00001827-…'], {'00001827-…': 'dddd…3c0f02xxxxxx0000'})
('E8:F6:0A:xx:xx:xx', 'NODE-ACCESS-01', -58, ['00001827-…'], {'00001827-…': 'dddd…e8f60axxxxxx0000'})
```

### 3bis.2. `BLUETOOTH_SCAN` phải kèm cờ `neverForLocation`

Thiếu cờ này, nền tảng coi mọi lần quét BLE là hành vi suy ra vị trí, nên khi công tắc
định vị của máy đang tắt (`settings get secure location_mode` == 0) nó **âm thầm** loại
bỏ toàn bộ kết quả quét: không exception, không `onScanFailed`, chỉ có
`Total number of results: 0` trong `dumpsys bluetooth_manager` — ghép nối không bao giờ
bắt đầu và log không hề báo lý do.

Cờ đã được khai báo (sửa 2026-08-26) và hai quyền `ACCESS_FINE_LOCATION` /
`ACCESS_COARSE_LOCATION` đã được gỡ bỏ cùng lúc: app không gọi bất kỳ API vị trí nào,
nên tuyên bố này là chính xác và việc dò node **không còn phụ thuộc công tắc định vị**.

Sau mỗi lần sửa `AndroidManifest.xml`, kiểm chứng cờ vẫn còn trong APK đã build:

```bash
out/host/linux-x86/bin/aapt2 dump permissions \
    out/target/product/rpi4/system/priv-app/SmartHomeSystem/SmartHomeSystem.apk \
    | grep BLUETOOTH_SCAN
# uses-permission: name='android.permission.BLUETOOTH_SCAN' usesPermissionFlags='neverForLocation'
```

> ⚠️ XML **cấm** chuỗi `--` bên trong comment. Một comment giải thích đặt trên khối
> `uses-permission` mà chứa `--` sẽ làm aapt2 báo
> `error: not well-formed (invalid token)` và build thất bại.

### 3bis.3. Xác nhận gateway đã thấy node

```bash
adb shell logcat -d -s BleMeshService NordicMeshController
# I BleMeshService: Found BLE node: NODE-ENV-01 [3C:0F:02:xx:xx:xx] (rssi: -41 dBm, proxy: false)
# I BleMeshService: Mesh candidate address=3C:0F:02:xx:xx:xx proxy=false

adb shell su 0 dumpsys bluetooth_manager | sed -n '/GATT Scanner Map/,/GATT Advertiser/p'
# "Total number of results" phải > 0
```

> ⏱️ BLE và Wi-Fi trên Pi 4 dùng chung một radio, nên kết quả quét thưa: lần phát hiện
> đầu tiên thường mất 8–60 s sau khi bắt đầu quét. Cửa sổ 120 s của node vẫn đủ, nhưng
> đừng kỳ vọng thấy ngay lập tức.

---

## 4. Bộ Công Cụ Edge AI & Kiểm Thử Mô Hình (`secure-face-access-3ddfa`)

### 4.1. Cài đặt Môi trường Python
```bash
cd /home/huynn/smart_home/secure-face-access-3ddfa
bash scripts/setup_env.sh
source .venv/bin/activate
```

### 4.2. Chạy Kiểm Thử Khói (Smoke Test) & Đánh Giá Mô Hình
```bash
# Kiểm tra tải trọng lượng mô hình ONNX và inference:
python scripts/inference_smoke.py

# Chạy toàn bộ test suite:
pytest -v
```

---

## 5. Danh Mục Cổng Kết Nối & Kiểm Tra Trực Quan

```bash
# Xem log nhận diện khuôn mặt và camera trên Raspberry Pi 4:
adb logcat -s FacePipelineController:V CameraAccessController:V YuNetDetector:V

# Chụp ảnh màn hình giao diện hiện tại từ Raspberry Pi:
adb exec-out screencap -p > /tmp/rpi_screenshot.png
```
