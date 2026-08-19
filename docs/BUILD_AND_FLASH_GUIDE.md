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
lunch aosp_rpi4-userdebug

# Biên dịch module SmartHomeSystem (sử dụng cgroup quản lý bộ nhớ)
systemd-run --user --scope -p ManagedOOMMemoryPressure=auto -p ManagedOOMSwap=auto   bash scripts/build_smarthome.sh SmartHomeSystem
```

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
# Ví dụ: bash scripts/install_smarthome.sh 192.168.16.122
```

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
pio run -e esp32-s3-devkitc-1

# 2. Cắm cáp USB vào cổng COM/UART của board ESP32-S3 và nạp:
pio run -e esp32-s3-devkitc-1 -t upload

# 3. Mở Serial Monitor theo dõi log xác thực và BLE Mesh:
pio device monitor -b 115200
```

### 2.3. Chạy Bộ Kiểm Thử (Unit Tests)
```bash
cd /home/huynn/smart_home/node_rfid_finger_print
pio test -e native
```

---

## 3. Node Cảm Biến Môi Trường (Environment Sensor Node - `node_sensor_enviroment`)

Firmware chạy trên **ESP32-S3** điều khiển:
- Cảm biến khí hậu & chất lượng khí **BME680** (I2C) & **DHT22**.
- Cảm biến nồng độ khí CO **MQ-7** (ADC1 + PWM Heater).
- Cảm biến bụi mịn **GP2Y1014AU0F** (ADC1 + Optical Pulse).
- Màn hình màu **ST7789** IPS 240x240 (SPI).

### 3.1. Biên Dịch & Nạp Code
```bash
cd /home/huynn/smart_home/node_sensor_enviroment

# 1. Biên dịch firmware
pio run -e esp32-s3-devkitc-1

# 2. Nạp code vào ESP32-S3 qua USB:
pio run -e esp32-s3-devkitc-1 -t upload

# 3. Theo dõi chu kỳ lấy mẫu và truyền dữ liệu BLE Mesh:
pio device monitor -b 115200
```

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
