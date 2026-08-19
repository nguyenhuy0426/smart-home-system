# Chạy hệ thống và enroll khuôn mặt bằng ESP32-CAM

Hướng dẫn thao tác cho người vận hành. Board chỉ gửi frame; laptop làm toàn bộ
phần detect, landmark, quality gate, matching và ra quyết định.

## 0. Kiểm tra board còn sống

```bash
curl -s http://192.168.16.115/status
```

Mong đợi:

```json
{"status":"ok","connected":true,"ssid":"...","ip":"192.168.16.115",
 "rtsp":"rtsp://192.168.16.115:8554/mjpeg/1","streaming":false,"rssi":-40,...}
```

- `connected:true` — board đã vào router.
- `streaming:false` — chưa có ai xem stream. Đang chạy pipeline thì phải là `true`.
- `rssi` tốt: −30…−60 dBm. Dưới −70 sẽ rớt frame.

Không trả lời? Xem mục [Board đổi IP hoặc mất mạng](#board-đổi-ip-hoặc-mất-mạng).

## 1. Mở dashboard

```bash
cd /home/huynn/secure-face-access-3ddfa
./scripts/run_ui.sh
```

Script tự chạy `validate-assets` trước (kiểm tra digest của model), rồi mở UI.
Nếu nó báo thiếu venv hoặc config thì chạy `./scripts/setup_env.sh` trước.

Chỉ mở được **một** dashboard tại một thời điểm — mở cái thứ hai sẽ bị chặn và
báo PID của cái đang chạy.

## 2. Trỏ dashboard vào ESP32-CAM

Trong ô lệnh của dashboard, gõ:

```
*003
```

Hộp thoại **Kết nối camera** mở ra. Có hai tình huống:

**Board đã ở trên mạng rồi** (trường hợp bình thường) — bỏ qua phần nhập WiFi.
Xuống ô IP ở dưới, nhập `192.168.16.115`, bấm **Kiểm tra**. Dashboard hỏi
`/status`, hiện URL RTSP. Bấm **Dùng nguồn này**.

**Board chưa có mạng, hoặc đổi router** — làm theo mục
[Cấp WiFi mới cho board](#cấp-wifi-mới-cho-board).

Sau khi bấm "Dùng nguồn này", thanh nguồn phía trên chuyển sang `RTSP` với URL
`rtsp://192.168.16.115:8554/mjpeg/1`. Bấm **Bắt đầu**. Khung hình live hiện ra.

> Dashboard **không** ghi vào `config.yaml` — nó chỉ nạp URL vào thanh nguồn của
> phiên đang chạy. Lần mở sau phải làm lại `*003`, hoặc dùng biến môi trường ở
> mục 5.

## 3. Enroll khuôn mặt

### Tạo người trước (nếu chưa có)

```bash
.venv/bin/face-access --config config.yaml add-person \
  --employee-code EMP-002 --display-name "Nguyen Van A"
.venv/bin/face-access --config config.yaml list-persons
```

Cột đầu tiên là **person-id** (UUID) — đó là thứ lệnh enroll cần, không phải mã
nhân viên.

### Enroll từ dashboard

Gõ `*001` trong ô lệnh. Chọn người, bấm bắt đầu, giữ mặt trong khung cho tới khi
đủ số mẫu, rồi **Lưu**.

### Enroll từ dòng lệnh

```bash
FACE_ACCESS_CAMERA_SOURCE='rtsp://192.168.16.115:8554/mjpeg/1' \
  .venv/bin/face-access --config config.yaml enroll \
  --person-id <UUID> --samples 8 --interval 0.5
```

`--samples` nhận 3–20. Mặc định 8 là hợp lý.

### Chụp thế nào cho qua được quality gate

ESP32-CAM cho frame **640×480**, nhỏ hơn webcam. Ngưỡng trong `config.yaml`:

| Ngưỡng | Giá trị | Nghĩa là |
|--------|---------|----------|
| `min_face_size` | 96 px | Mặt phải chiếm ít nhất ~1/5 chiều ngang khung → ngồi cách camera **40–60 cm** |
| `max_abs_yaw` | 35° | Không quay đầu quá nhiều sang ngang |
| `max_abs_pitch` | 25° | Không cúi/ngẩng quá nhiều |
| `max_abs_roll` | 25° | Không nghiêng đầu quá nhiều |
| `blur_variance_threshold` | 0.02 | Đủ nét — ngồi yên, đừng để ngược sáng |

Mẫu bị loại thì dashboard báo lý do. Ngồi gần hơn giải quyết được đa số trường
hợp; ngược sáng (cửa sổ phía sau) là nguyên nhân phổ biến thứ hai.

Nên lấy mẫu ở vài góc nhẹ khác nhau thay vì 8 mẫu giống hệt — template sẽ bao
được nhiều tư thế hơn khi nhận diện.

## 4. Chạy nhận diện

Từ dashboard: sau khi `*003` + **Bắt đầu**, khung live đã chạy pipeline đầy đủ.

Từ dòng lệnh:

```bash
FACE_ACCESS_CAMERA_SOURCE='rtsp://192.168.16.115:8554/mjpeg/1' \
  .venv/bin/face-access --config config.yaml run --preview
```

Cửa mở vẫn đang tắt (`door_actuation_enabled: false`) và ngưỡng chưa hiệu chuẩn
(`threshold_calibrated: false`), nên hệ thống chỉ ghi nhận, không điều khiển
relay. Đó là trạng thái đúng cho tới khi có PAD thật.

## 5. Đặt ESP32-CAM làm nguồn mặc định

Cách không đụng vào `config.yaml`:

```bash
export FACE_ACCESS_CAMERA_SOURCE='rtsp://192.168.16.115:8554/mjpeg/1'
```

Hoặc sửa `config.yaml`:

```yaml
camera:
  source: "rtsp://192.168.16.115:8554/mjpeg/1"
  width: 640
  height: 480
```

## Cấp WiFi mới cho board

Chỉ làm khi board **chưa vào được** mạng (đèn không lên `/status`, hoặc đổi
router).

1. Board không join được sẽ tự dựng AP **`ESP32CAM-Setup`**. Cho laptop vào AP
   đó (mật khẩu nằm trong `firmware/esp32cam_rtsp/include/secrets.h`).
2. Mở dashboard, gõ `*003`.
3. Nhập tên WiFi + mật khẩu của router, bấm **Kết nối**. Chờ tới 15 giây.
4. Thành công thì hộp thoại hiện IP mới và URL RTSP. Bấm **Dùng nguồn này**.
5. Cho laptop quay lại WiFi thường.

Quan trọng: bước 3 **phải làm khi laptop đang ở trong `ESP32CAM-Setup`**. Gửi
lệnh này qua đường mạng thường sẽ làm board chuyển mạng và đứt luôn kết nối đang
mang lệnh đó — board vẫn join nhưng bạn không nhận được trả lời.

Mật khẩu WiFi không được ghi log, không nằm trong thông báo lỗi, không được lưu
lại trên laptop.

## Board đổi IP hoặc mất mạng

Router cấp DHCP nên IP có thể đổi. Tìm lại:

```bash
nmap -sn 192.168.16.0/24 | grep -B2 -i esp
# hoặc quét cổng control
for i in $(seq 1 254); do
  curl -s -m 1 "http://192.168.16.$i/status" | grep -q facecam && echo "192.168.16.$i"
done
```

Đặt IP tĩnh (DHCP reservation) theo MAC của board trên router là cách bền hơn.

Nếu hoàn toàn không thấy board:

- Kiểm tra nguồn 5 V. OV2640 ăn dòng mạnh lúc chụp; chân 3V3 của USB-TTL không
  đủ. Dùng nguồn ≥ 500 mA. Board reset liên tục gần như luôn là do sụt áp.
- Cắm serial xem log: `pio device monitor -p /dev/ttyUSB0 -b 115200`.

## Giới hạn đã biết

- **Một client RTSP tại một thời điểm.** Đang mở VLC xem stream thì dashboard sẽ
  không lấy được frame. Đóng cái kia trước.
- **Không có PAD trên board.** Stream chỉ là pixel. Chống giả mạo là việc của
  laptop, và theo `docs/SECURITY.md` thì pose challenge hiện tại *không* thay
  thế được đánh giá ISO/IEC 30107.
- **RTSP và cổng 80 không có xác thực.** Giữ camera trong LAN/VLAN tin cậy.
  Tuyệt đối không NAT hai cổng này ra Internet.
