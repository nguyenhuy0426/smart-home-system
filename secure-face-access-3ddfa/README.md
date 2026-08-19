# Secure Face Access + Attendance với UniFace

Hệ thống nhận diện khuôn mặt chạy trên **Ubuntu 24.04**, dùng webcam laptop để thử nghiệm và có thể chuyển sang RTSP của ESP32-CAM. ESP32-CAM chỉ capture/stream; inference, database và authorization chạy trên laptop/server.

## Hệ thống làm gì

```text
Webcam hoặc ESP32-CAM RTSP
        -> RetinaFace (MNet-025) detection + 5-point landmarks
        -> HeadPose (MobileNetV2) yaw/pitch/roll
        -> quality gate (size, pose, blur, brightness, contrast)
        -> MiniFASNet (V1SE + V2 ensemble) passive PAD
        -> ArcFace (MobileFaceNet) 512-d embedding
        -> max-template-per-identity matching
        -> IoU tracking + temporal consensus
        -> authorization policy
        -> attendance event
        -> Face Assertion đã ký (chỉ khi passive PAD pass và threshold đã calibrate)
        -> ESP32 controller kết hợp RFID / fingerprint / PIN
        -> controller mới quyết định relay
```

RetinaFace và HeadPose **không nhận diện danh tính**. Trong dự án này chúng cung cấp detection, 5 landmark và head pose. ArcFace tạo embedding để so khớp danh tính. MiniFASNet là passive PAD chạy trên từng frame, độc lập với active head-turn challenge hiện có — cả hai lớp liveness cùng tồn tại, không cái nào thay thế cái kia.

## Trạng thái bảo mật mặc định

- Template được mã hóa bằng AES-256-GCM với một DEK ngẫu nhiên cho từng template.
- DEK được wrap bằng master key 256-bit nằm ngoài database.
- Không lưu ảnh enrollment mặc định.
- Không ghi embedding hoặc key vào log.
- Một frame đơn lẻ không đủ để xác nhận; hệ thống dùng temporal consensus.
- `face_assertion_enabled: false` và `threshold_calibrated: false` theo mặc định.
- Cờ calibrated chỉ hợp lệ khi có artifact đúng checksum, đúng hash model, aggregation,
  threshold và margin.
- Head-turn challenge (active) và MiniFASNet (passive PAD) cùng chạy; Face Assertion chỉ phát khi PAD pass (`liveness_security == "pad"`) và `require_pad_for_assertion: true` (mặc định). MiniFASNet chưa được benchmark trên phần cứng/môi trường triển khai của bạn — xem mục 9.
- Face node không có API mở cửa trực tiếp. ESP32 controller là relay owner duy nhất.

## Cấu trúc thư mục

```text
src/face_access/       mã nguồn hệ thống
tests/                 unit tests
docs/                  kiến trúc, security, training
scripts/               cài đặt và tải UniFace assets
models/                 UniFace cache (RetinaFace, ArcFace, MiniFASNet, HeadPose) + checksums.sha256
data/                   SQLite development database
secrets/                master key; không commit
config.example.yaml     cấu hình mẫu
```

## 1. Cài đặt Ubuntu 24.04

Giải nén, vào thư mục dự án rồi chạy:

```bash
cd secure-face-access-3ddfa
./scripts/install_ubuntu_packages.sh
./scripts/bootstrap_all.sh
```

`bootstrap_all.sh` thực hiện:

1. Tạo `.venv` bằng Python 3.10–3.12 và cài `uniface` (ONNX Runtime, thuần Python, không cần build extension).
2. Tải 5 model UniFace đã pin (RetinaFace MNet-025, ArcFace MobileFaceNet, MiniFASNet V1SE + V2, HeadPose MobileNetV2) vào `models/uniface_cache/`.
3. Kiểm tra SHA-256 từng file đã tải so với `models/checksums.sha256`.
4. Tạo master key mode `0600`, database và `config.yaml`.

Kiểm tra:

```bash
.venv/bin/face-access --config config.yaml validate-assets
.venv/bin/python scripts/inference_smoke.py --config config.yaml --image assets/smoke_face.jpg
.venv/bin/pytest -q
```

Inference smoke cần một ảnh mặt người thật đặt tại `--image` (không kèm sẵn trong repo) và chạy thật RetinaFace -> HeadPose -> ArcFace; camera webcam/RTSP vẫn phải được kiểm tra trên phần cứng triển khai.

### Khởi động giao diện vận hành

Từ thư mục gốc dự án, chạy một lệnh:

```bash
bash scripts/run_ui.sh
```

Launcher kiểm tra pinned model assets trước khi mở Local Face QA Dashboard.
Trong UI, dùng `Enrollment` để chọn nhân viên hiện có hoặc nhập employee code
và tên mới, thu đủ tám mẫu theo hướng dẫn, xác nhận lưu, rồi bấm `Start` để
tiếp tục nhận diện. Attendance mặc định ở dry-run và chỉ ghi khi người vận hành
bật công tắc tương ứng.

#### Lệnh nhanh trong dashboard

Ô **Lệnh** trên thanh command bar (cạnh nút `Start`/`Stop`) nhận mã tắt gõ
tay, Enter hoặc bấm `Chạy` để thực thi:

| Mã | Hành động |
|----|-----------|
| `*001` | Mở dialog `Enrollment` để enroll khuôn mặt mới |
| `*002` | Mở layout **Danh sách ID đã đăng ký** |

Layout `*002` liệt kê mã nhân viên, tên, số mẫu còn hoạt động và trạng thái
từng người. Mỗi dòng có nút `Xóa`; do thu hồi sinh trắc là hành động không
thể hoàn tác, cần bấm hai lần để xác nhận (`Xóa` -> `Xác nhận?` -> thực thi).

Lưu ý quan trọng: "xóa" ở đây là **thu hồi**, không phải xóa dòng database.
Toàn bộ template sinh trắc của người đó bị vô hiệu ngay lập tức (kể cả với
phiên nhận diện đang chạy) và người đó không thể enroll lại dưới cùng ID,
nhưng lịch sử chấm công (`attendance_events`) vẫn được giữ nguyên để phục vụ
kiểm toán. Cả hai mã đều yêu cầu capability `ENROLLMENT` — nếu dashboard khởi
động ở chế độ chỉ chẩn đoán (thiếu asset, thiếu DB...), lệnh sẽ báo lỗi thay
vì âm thầm bỏ qua.

## 2. Test webcam laptop

Kiểm tra camera Linux:

```bash
sudo apt install -y v4l-utils
v4l2-ctl --list-devices
```

`config.yaml` mặc định:

```yaml
camera:
  source: "0"
```

Tạo nhân viên:

```bash
.venv/bin/face-access --config config.yaml add-person \
  --employee-code EMP-001 \
  --display-name "Nguyen Van A"
```

Lệnh trả về một UUID. Dùng UUID đó để enrollment:

```bash
.venv/bin/face-access --config config.yaml enroll \
  --person-id UUID_VUA_NHAN \
  --samples 8
```

Trong lúc enrollment:

- Chỉ một người xuất hiện.
- Thu đủ ba bucket: nhìn thẳng, quay trái và quay phải.
- Quality gate từ chối sai pose, face nhỏ, blur, thiếu/thừa sáng và contrast thấp.
- Toàn bộ mẫu phải identity-consistent và không trùng identity khác đang active.
- Chỉ so với template đúng model name/version.
- Mọi template của lượt enrollment được ghi trong một transaction; bấm `q` không lưu gì.

Chạy nhận diện:

```bash
.venv/bin/face-access --config config.yaml run --preview
```

Bấm `q` để thoát.

## 3. Dùng ESP32-CAM RTSP

Không thay đổi AI pipeline. Chỉ đổi nguồn camera trong `config.yaml` hoặc dùng biến môi trường:

```bash
export FACE_ACCESS_CAMERA_SOURCE='rtsp://HOST:PORT/PATH'
.venv/bin/face-access --config config.yaml run --preview
```

Không commit RTSP URL nếu URL chứa username/password. Đặt camera và server trong VLAN/LAN riêng; không mở RTSP trực tiếp ra Internet.

OpenCV sẽ reconnect khi đọc frame lỗi. `CAP_PROP_BUFFERSIZE=1` được yêu cầu để giảm frame cũ, nhưng backend có thể bỏ qua thuộc tính này; cần đo latency thực tế với stream ESP32-CAM.

## 4. API quản lý

```bash
.venv/bin/face-access --config config.yaml serve --host 127.0.0.1 --port 8080
```

Endpoints:

```text
GET  /health
GET  /v1/persons
POST /v1/persons
GET  /v1/events?limit=100
```

Enrollment chỉ hỗ trợ local CLI trong bản này để tránh xây một endpoint upload biometric chưa có authentication/TLS policy hoàn chỉnh.

## 5. SQLite và PostgreSQL

Mặc định dùng SQLite để test:

```yaml
database:
  url: sqlite:///data/face_access.db
```

Production nên dùng PostgreSQL. Không đặt password trong Git:

```bash
export FACE_ACCESS_DATABASE_URL='postgresql+psycopg://USER:PASSWORD@127.0.0.1:5432/face_access'
.venv/bin/pip install -e '.[postgres]'
```

Master key có thể đổi vị trí bằng:

```bash
export FACE_ACCESS_MASTER_KEY_FILE='/đường/dẫn/bảo/mật/master_key.b64'
```

Mất master key đồng nghĩa không thể giải mã template. Backup key phải tách khỏi backup database.

## 6. Có cần train trên Kaggle không?

**Không cần train model trên Kaggle để triển khai bản đầu.**

Bạn dùng ba loại dữ liệu khác nhau:

1. **RetinaFace + HeadPose pretrained model**: dùng trực tiếp cho detection/alignment/head pose, không cần train lại.
2. **ArcFace (MobileFaceNet) pretrained model**: dùng trực tiếp để tạo embedding 512 chiều; không train classifier theo danh sách nhân viên.
3. **Enrollment data của nhân viên**: thu tại chỗ, tạo encrypted template trong database. Đây không phải training set công khai.

Việc bắt buộc trước production là **calibration**, không phải huấn luyện từ đầu:

- Thu ảnh/video có sự đồng ý từ người đã đăng ký và một nhóm impostor riêng.
- Chạy đúng camera, khoảng cách và ánh sáng sẽ triển khai.
- Đo FAR, FRR, TAR và chọn `cosine_threshold` cùng `second_best_margin` đáp ứng rủi ro thực tế.
- Sau khi có báo cáo calibration, đặt `threshold_calibrated: true`.

Chỉ cân nhắc Kaggle/GPU training khi kiểm thử cho thấy một vấn đề đã đo được:

- Domain shift lớn do camera/ánh sáng/góc mặt.
- PAD thất bại với ảnh in hoặc màn hình trong môi trường của bạn.
- Cần fine-tune một PAD model bằng dataset có giấy phép phù hợp.

Không dùng LFW, CelebA hoặc dataset public làm database nhân viên. Không upload ảnh nhân viên lên Kaggle/Hugging Face/Roboflow.

## 7. Hiệu chỉnh threshold

Giá trị 0.40 trong cấu hình là điểm khởi đầu tạm thời cho ArcFace (MobileFaceNet), không phải threshold OpenCV-Zoo-style đã chứng minh và không phải ngưỡng đã chứng minh cho cửa nhà/văn phòng của bạn. second_best_margin cũng phải được hiệu chỉnh.

Chuẩn bị CSV score identity-level (mỗi candidate đã là max cosine trên các
template của identity đó) với header:

    split,probe_id,probe_session_id,probe_person_id,candidate_person_id,score

- split chỉ nhận development hoặc evaluation; session giữa hai split không được trùng.
- Probe unknown dùng probe_person_id=__unknown__.
- Mỗi split phải có known và unknown probes. Với target FPIR p, mỗi split cần
  ít nhất ceil(1/p) unknown probes.

Chạy:

    .venv/bin/face-access --config config.yaml calibrate-scores \
      --scores calibration/scores.csv \
      --output calibration/arcface-production.json \
      --target-fpir 0.001

Lệnh chọn operating point trên development split và chỉ báo cáo FPIR/FNIR trên
evaluation split. Sau đó copy đúng cosine_threshold, second_best_margin,
calibration_file và artifact_sha256 được in ra vào cấu hình trước khi đặt
threshold_calibrated: true. Runtime kiểm tra checksum artifact, hash model,
model name/version và aggregation; cờ boolean đơn lẻ không còn đủ.

## 8. Face Assertion và ESP32 controller

Face node không mở cửa và không phát lệnh điều khiển relay. Luồng production:

    ESP32 tạo challenge ngẫu nhiên >=128 bit
      -> face node: identity + consensus + calibrated threshold + production PAD
      -> ký Face Assertion TTL tối đa 5 giây, bind challenge + controller
      -> ESP32 verify signature/audience/challenge/TTL/allowlist/replay
      -> ESP32 kết hợp RFID / fingerprint / PIN theo policy cục bộ
      -> chỉ ESP32 mới điều khiển relay

Module face_assertion.py có codec/signer/verifier và security tests. Pipeline
phát assertion khi liveness_security == "pad" (MiniFASNet V1SE+V2 ensemble pass)
và threshold_calibrated: true — cả hai điều kiện đều fail-closed theo mặc định.
Không được hạ require_pad_for_assertion trong triển khai cửa thật, và không
được xem MiniFASNet đã đủ chuẩn ISO/IEC 30107 chỉ vì nó chạy được; xem
docs/SECURITY.md. Xem docs/FACE_ASSERTION_PROTOCOL.md để implement phía ESP-IDF.

## 9. Giới hạn hiện tại

- MiniFASNet đi kèm nhưng **chưa được đo FAR/FRR/APCER/BPCER trên môi trường
  triển khai của bạn**; đừng xem nó là PAD đã chứng minh chỉ vì nó chạy được.
- Không có TLS/authentication cho management API; API mặc định bind `127.0.0.1`.
- `Base.metadata.create_all()` phù hợp MVP; production cần Alembic migration.
- Đổi backend nhận diện (SFace 128-d -> ArcFace 512-d) làm mọi template cũ
  không còn khớp kích thước vector; toàn bộ nhân viên phải enroll lại và
  threshold phải hiệu chỉnh lại từ đầu (xem mục 7).
- Chưa benchmark trên phần cứng cụ thể của bạn.
- Model/weight license phải được tái kiểm tra trước commercial deployment.

## 10. Lệnh hữu ích

```bash
# Liệt kê người
.venv/bin/face-access --config config.yaml list-persons

# Kiểm tra source compile và unit tests
.venv/bin/python -m compileall -q src
.venv/bin/pytest -q

# API
.venv/bin/face-access --config config.yaml serve

# Local Face QA Dashboard (CLI + tests riêng cho dashboard nằm trong worktree)
bash scripts/run_ui.sh
cd .worktrees/local-face-qa-dashboard && ../../.venv/bin/pytest -q
```

Đọc thêm:

- `docs/ARCHITECTURE.md`
- `docs/SECURITY.md`
- `docs/TRAINING.md`
- `THIRD_PARTY_NOTICES.md`
