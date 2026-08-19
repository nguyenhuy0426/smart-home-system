# Security Audit & Remediation Plan

Ngày audit: 2026-08-03
Phạm vi: toàn bộ `/home/huynn/secure-face-access-3ddfa/` (src, scripts, config, docker, docs)
Công cụ: AgentShield (Grade A — không có finding vì repo không chứa cấu hình agent/hook/MCP), Bandit (1 finding LOW), review thủ công toàn bộ 20 module Python.

---

## Phần 1 — Danh sách lỗ hổng

### CRITICAL

#### C1. API quản trị không có bất kỳ lớp xác thực nào
`src/face_access/api.py:15-38`

Cả bốn endpoint đều mở hoàn toàn: `GET /v1/persons` trả về toàn bộ danh sách nhân viên (mã NV + tên), `POST /v1/persons` cho phép bất kỳ ai tạo identity mới, `GET /v1/events` trả về toàn bộ lịch sử ra vào. Không có authentication, authorization, rate limiting, audit log, hay CORS policy.

Mặc định `serve` bind `127.0.0.1`, nhưng `cli.py:207` cho phép `--host 0.0.0.0` và không có cảnh báo nào. Chỉ cần một lần deploy sai cờ là toàn bộ PII và lịch sử điểm danh bị lộ ra mạng.

Kịch bản khai thác: `curl http://<host>:8080/v1/events?limit=1000` → toàn bộ dữ liệu chấm công của mọi nhân viên, dùng để suy ra lịch trình sinh hoạt cá nhân.

#### C2. Enroll không có PAD và không chống chèn danh tính (identity poisoning)
`src/face_access/cli.py:88-135`

Quy trình enroll chỉ kiểm tra chất lượng ảnh (kích thước khuôn mặt, góc pose, độ nét). Một tấm ảnh in màu hoặc ảnh hiển thị trên màn hình điện thoại vượt qua toàn bộ các kiểm tra này. Không có liveness challenge, không có PAD, không có xác nhận của người vận hành.

Nghiêm trọng hơn: hệ thống **không kiểm tra xem embedding sắp lưu có trùng với người khác đã enroll hay không**. Kẻ tấn công có quyền chạy CLI (hoặc chiếm được phiên vận hành) có thể enroll khuôn mặt của chính mình vào `--person-id` của giám đốc. Từ thời điểm đó, khuôn mặt attacker khớp hợp lệ với danh tính nạn nhân, và log audit ghi nhận đúng tên nạn nhân.

Không có giới hạn số template mỗi người, không có ràng buộc "một khuôn mặt chỉ thuộc một danh tính".

### HIGH

#### H1. Kiểm tra `second_best_margin` bị vô hiệu hoá — hệ thống với cấu hình mặc định gần như không thể nhận diện ai
`src/face_access/matching.py:47-53` kết hợp `src/face_access/cli.py:127-133`

`cmd_enroll` lưu mỗi mẫu thành **một profile row riêng biệt** (mặc định 8 mẫu → 8 row cho cùng một người). `list_active_templates()` trả về từng row thành một `TemplateRecord` độc lập. Trong `Matcher.match`, `scored[1]` — "second best" — do đó hầu như luôn là **một template khác của chính người đó**, không phải người khác.

Hai mẫu của cùng một người chụp cách nhau vài giây thường có cosine similarity ≈ 0.9+, nên `best_score - second_best` ≈ 0.01–0.05, nhỏ hơn `second_best_margin` mặc định 0.05 → luôn trả `ambiguous_match` → **không ai được nhận diện**.

Hệ quả bảo mật: người vận hành gặp lỗi này sẽ hạ `second_best_margin` về 0 để hệ thống chạy được, qua đó xoá bỏ hoàn toàn lớp phòng vệ chống nhận nhầm người. Margin cần được tính giữa người tốt nhất và **người khác** tốt nhất (inter-person), không phải giữa hai template bất kỳ.

#### H2. Trạng thái liveness gắn với track ID, không gắn với danh tính — cho phép đánh tráo khuôn mặt trong cùng track
`src/face_access/liveness.py:39-59`, `src/face_access/pipeline.py:102-119`, `src/face_access/tracking.py:36-70`

`PoseChallenge` lưu trạng thái theo `track_id`. `IoUTracker` gán track thuần bằng IoU của bounding box, không dùng đặc trưng ngoại hình (appearance embedding). Khi hai khuôn mặt hoán đổi vị trí trong khung hình, hoặc một người bước ra và người khác bước vào đúng vị trí đó trong vòng 5 frame (`max_missed_frames=5`), track ID được kế thừa cùng toàn bộ tiến độ challenge đã hoàn thành.

Ngoài ra, trạng thái PASSED bị xoá ngay khi trả về (`liveness.py:57`), nên ở frame kế tiếp challenge khởi tạo lại từ stage 0. Cửa chỉ mở được nếu consensus và liveness PASSED rơi đúng vào cùng một frame — vừa là lỗi chức năng, vừa khiến hành vi bảo mật không tất định.

#### H3. Model weights tải về không được xác minh checksum
`scripts/bootstrap_3ddfa.sh:17-24`, `scripts/download_sface.sh:7-16`

`bootstrap_3ddfa.sh` tải hai file ONNX từ Google Drive bằng `gdown --id`, và chỉ **in ra** sha256 sau khi tải xong — không so sánh với giá trị đã pin. `download_sface.sh` chỉ kiểm tra file lớn hơn 1MB.

Google Drive file ID có thể bị chủ sở hữu thay nội dung bất cứ lúc nào; kênh phân phối không có tính bất biến. Một model nhận diện bị thay thế có thể chứa backdoor (ví dụ: luôn sinh embedding cố định cho một mẫu trigger nhất định), khiến toàn bộ hệ thống kiểm soát ra vào bị vô hiệu mà không để lại dấu vết trong log.

`bootstrap_3ddfa.sh:26-29` còn chạy `sh ./build.sh` của upstream — thực thi mã tuỳ ý từ repo bên thứ ba.

#### H4. Database chứa PII ở quyền đọc công khai
`data/face_access.db` — mode `0644`

File chứa `employee_code`, `display_name`, toàn bộ lịch sử ra vào, và ciphertext của template. Mọi tài khoản local trên máy đều đọc được. Master key được bảo vệ đúng (`0600`) nhưng nằm cùng cây thư mục — nếu một lỗ hổng path traversal hoặc backup sai cấu hình lộ cả hai, template giải mã được hoàn toàn.

`docs/SECURITY.md:19-20` yêu cầu tách key khỏi DB, nhưng `config.yaml` mặc định đặt cả hai trong repo.

### MEDIUM

#### M1. Rò rỉ bộ nhớ không giới hạn ở ba cấu trúc trạng thái (DoS chậm)
`tracking.py:81-83`, `liveness.py:37`, `attendance.py:11`

`TemporalConsensus._history` là `defaultdict` không bao giờ được dọn — `clear()` tồn tại nhưng pipeline không gọi. Tương tự `PoseChallenge._states` chỉ xoá khi PASS/timeout, và `AttendanceCooldown._last` giữ entry vĩnh viễn. Track ID tăng đơn điệu, nên một camera chạy liên tục ở khu vực đông người sẽ tích luỹ hàng trăm nghìn entry cho tới khi hết RAM.

#### M2. `cosine_threshold` không có sàn an toàn
`config.py:113`, `matching.py:24-25`

Matcher chấp nhận `cosine_threshold` trong `[-1, 1]`. Đặt giá trị âm khiến mọi khuôn mặt đều khớp. Không có validation ở tầng config, không có cảnh báo khi giá trị thấp bất thường. Giá trị mặc định 0.363 là ngưỡng tham khảo của OpenCV Zoo, chưa hiệu chỉnh cho tập người dùng thực tế (`threshold_calibrated: false`).

#### M3. Ghi nhận sự kiện với nhãn sai lệch trong audit log
`pipeline.py:121-136`

Audit ban đầu phát hiện attendance và quyết định điều khiển vật lý bị diễn giải như cùng một kết quả. Kiến trúc hiện tại đã tách `attendance_accepted` khỏi `face_assertion_eligible`; face node chỉ đánh giá khả năng phát một factor và ESP32 controller mới chạy policy vật lý cuối cùng.

#### M4. Enroll không nguyên tử, và không kiểm tra `person_id` trước khi thu thập
`cli.py:88-135`

`--person-id` không tồn tại chỉ bị phát hiện ở `add_template` — sau khi người dùng đã đứng quay 8 mẫu. Tệ hơn, vòng lặp lưu từng template một; nếu lỗi xảy ra ở mẫu thứ 5, bốn template đã nằm trong DB, tạo profile enroll dở dang không ai biết.

#### M5. Ranh giới relay và replay chưa an toàn — đã khắc phục ở Face Assertion v1

Đường điều khiển relay trực tiếp từ face node đã bị xóa. Face Assertion v1 chỉ
chứng minh một face factor ngắn hạn, bind challenge và audience controller, giới
hạn TTL, chống replay/downgrade và không chứa thao tác relay. ESP32 controller
consume challenge rồi tự áp dụng policy cục bộ trước khi quyết định vật lý.

#### M6. Không có audit log cho thao tác quản trị
`repository.py:30-99`

`create_person`, `add_template`, `revoke_template`, `deactivate_person` đều không ghi lại ai thực hiện, khi nào. Bảng `attendance_events` chỉ ghi sự kiện nhận diện. Không thể phát hiện hồi tố kịch bản tấn công C2.

#### M7. Không có cơ chế xoay vòng master key
`crypto.py:53-68`, `runtime.py:15-20`

Không có versioning cho key, không có công cụ re-wrap DEK. Khi key bị lộ, cách duy nhất là enroll lại toàn bộ nhân sự.

### LOW

- **L1** — `camera.py:70`: dùng `assert` (Bandit B101); biến mất khi chạy với `python -O`.
- **L2** — `cli.py:219-221`: in `str(exc)` ra stderr, có thể lộ đường dẫn hệ thống tuyệt đối.
- **L3** — `repository.py:135-141`: `get_raw_template_row` trả nguyên row chứa ciphertext và nonce ra ngoài lớp repository; hiện chỉ dùng trong test nhưng là footgun.
- **L4** — `config.py:133`: `require_private_key_permissions` có thể tắt qua config, vô hiệu hoá kiểm tra quyền 0600.
- **L5** — `threeddfa.py:62-66`: `sys.path.insert(0, root)` rồi `importlib.import_module` — chèn thư mục bên thứ ba lên đầu đường dẫn tìm module, ưu tiên hơn cả stdlib.

---

## Phần 2 — Kế hoạch khắc phục

### Giai đoạn 0 — Chặn ngay (nửa ngày) — ✅ ĐÃ HOÀN THÀNH 2026-08-03

Ba việc làm được ngay mà không cần thiết kế lại:

1. **Quyền file DB (H4)** — ✅ `data/face_access.db` đã chuyển về `600`. Module mới `src/face_access/permissions.py` gom logic kiểm tra quyền dùng chung cho cả master key và file DB. `build_database` trong `runtime.py` *tạo sẵn* file SQLite ở chế độ `600` bằng `os.open(O_CREAT|O_EXCL)` trước khi SQLAlchemy chạm vào nó, rồi mới xác minh — nếu siết quyền sau khi `create_schema()` thì có một khoảng thời gian file nằm ở quyền theo umask (thường `644`), và nếu tiến trình chết trong khoảng đó thì file ở lại trạng thái world-readable vĩnh viễn. File đã tồn tại thì được *xác minh* chứ không âm thầm `chmod`, để người vận hành biết PII đã từng bị phơi bày.

   Kiểm tra quyền không chỉ nhìn mode bits: nó từ chối cả file thuộc uid khác (file `0600` của người khác là file bị cài cắm, không phải file riêng tư) và từ chối symlink (quyền chặt trên link không nói gì về đích thật). Trên nền tảng không phải POSIX, việc bỏ qua kiểm tra được ghi log cảnh báo thay vì im lặng.

2. **Pin checksum model (H3)** — ✅ `models/checksums.sha256` pin cả ba trọng số. Module `src/face_access/integrity.py` cung cấp API, CLI (`python -m face_access.integrity --delete-on-mismatch`), và hàm `require_pinned_files` fail-closed. Verify chạy ở **hai chỗ**:
   - *Lúc tải*: `scripts/verify_pinned_file.sh` gọi từ `download_sface.sh` (kiểm tra file `.tmp` trước khi đưa vào vị trí pipeline đọc) và `bootstrap_3ddfa.sh`. Sai digest thì xoá file, exit khác 0.
   - *Lúc nạp model*: `cli.verify_model_integrity` chạy trong `_models()` nên `run`, `enroll` và `validate-assets` đều kiểm tra lại. Nếu chỉ verify lúc bootstrap thì một trọng số bị thay sau đó — do remount volume, container tái dùng thư mục `models/` đã cache, hay host bị chiếm — vẫn được nạp mà không ai biết.

   Trọng số không có digest trong manifest bị **từ chối**, không phải bỏ qua. Manifest cũng từ chối đường dẫn tuyệt đối và `..`: khi join, đường dẫn tuyệt đối thay thế hoàn toàn root và `..` đi ra ngoài root, nên một manifest không tin cậy cộng với `--delete-on-mismatch` có thể xoá file bất kỳ trên máy.

3. **Sàn ngưỡng và Face Assertion (M2)** — ✅ `MIN_COSINE_THRESHOLD = 0.25` trong `config.py`; `load_config` từ chối cấu hình dưới sàn và chỉ cho phép `face_assertion_enabled: true` khi calibration artifact đã được bind với model, aggregation, threshold và margin. Guard đặt trong `load_config` nên áp dụng cho mọi lệnh, không riêng `run`.

   Cần nói thẳng giới hạn: `threshold_calibrated` là một cờ do người triển khai tự khai trong YAML, không ràng buộc với bằng chứng nào cả. Nó là hàng rào quy trình để chặn nhầm lẫn, không phải bảo đảm kỹ thuật — ai sửa được config thì vượt được. Phần 4 Lớp 5 sẽ thay bằng ràng buộc với báo cáo hiệu chỉnh thật.

Độ tin cậy của digest khác nhau giữa các file, và điều này được ghi rõ trong manifest: bản SFace đã được tải lại từ OpenCV Zoo và so byte nên digest là *authoritative*; hai trọng số 3DDFA đến từ Google Drive không có digest do upstream công bố nên chỉ là mốc *trust-on-first-use* — chúng phát hiện được thay đổi về sau nhưng không chứng minh được lần tải đầu là sạch.

Kiểm thử: 50 test pass, gồm `tests/test_file_permissions.py`, `tests/test_integrity.py`, `tests/test_runtime_database.py`, và bốn test mới trong `tests/test_config_camera.py`. Các test tiêu cực bao đúng những đường tấn công ở trên: file thuộc uid khác, symlink, quyền file tại thời điểm `create_schema()` chạy, manifest thoát khỏi root, và trọng số không được pin.

### Giai đoạn 1 — Bịt lỗ hổng CRITICAL/HIGH (3–4 ngày)

**Bước 1.1 — Xác thực cho API (C1).** Thêm middleware API key với `secrets.compare_digest`, đọc key từ biến môi trường. Phân tách hai vai trò: `viewer` (chỉ GET) và `operator` (POST). Thêm rate limit theo IP cho endpoint ghi. Ép `serve` từ chối bind địa chỉ không phải loopback trừ khi có cờ `--i-understand-exposure` kèm cấu hình TLS. Ghi mọi request đổi trạng thái vào audit log.

**Bước 1.2 — Sửa logic margin (H1).** Đây là thay đổi nền tảng, nên làm trước các cải tiến độ chính xác. Gom template theo `person_id`, tính điểm mỗi người bằng max (hoặc trung bình top-k) trên các template của người đó, rồi so margin giữa người tốt nhất và người tốt nhì. Viết test bao trường hợp "một người có 8 template" — test hiện tại chỉ dùng một template mỗi người nên không phát hiện được bug này.

**Bước 1.3 — Gắn liveness vào danh tính (H2).** Chuyển state key của `PoseChallenge` từ `track_id` sang `(track_id, person_id)`. Bổ sung kiểm tra tính liên tục của embedding trong track: nếu cosine giữa frame hiện tại và frame trước trong cùng track tụt dưới ngưỡng, huỷ track và reset toàn bộ challenge. Giữ trạng thái PASSED trong một cửa sổ hiệu lực (ví dụ 3 giây) thay vì xoá ngay, để consensus và liveness không phải trùng đúng một frame.

**Bước 1.4 — Bảo vệ enroll (C2).** Chi tiết ở Phần 3.

### Giai đoạn 2 — MEDIUM (2–3 ngày)

Dọn state theo TTL cho cả ba cấu trúc ở M1 (dùng `OrderedDict` có giới hạn kích thước, hoặc quét dọn định kỳ theo `time.monotonic`). Sửa nhãn event để phản ánh riêng `auth.attendance_accepted`, `auth.face_assertion_eligible` và `auth.reason` (M3). Bọc toàn bộ enroll trong một transaction, kiểm tra `person_id` trước khi mở camera (M4). Thêm bảng `audit_log` với `actor`, `action`, `target_id`, `occurred_at` (M6). Thiết kế `key_version` trong `biometric_profiles` cùng lệnh `rotate-key` để re-wrap DEK mà không phải giải mã lại embedding gốc (M7).

### Giai đoạn 3 — LOW + hardening (1 ngày)

Thay `assert` bằng exception thật. Chỉ in thông điệp lỗi rút gọn ở CLI, log chi tiết vào file với quyền hạn chế. Bỏ `get_raw_template_row` khỏi API công khai của repository. Bỏ khả năng tắt kiểm tra quyền key file.

---

## Phần 3 — Cải tiến quy trình Enroll

### Vấn đề hiện tại

Quy trình hiện tại yêu cầu người dùng "slowly vary head pose" nhưng không hướng dẫn cụ thể, không cho biết đã thu được góc nào, và dedup bằng `np.allclose(atol=1e-6)` — ngưỡng này gần như không bao giờ chặn được gì, nên nếu người dùng ngồi yên, cả 8 mẫu gần như trùng nhau. Kết quả là một profile không bao phủ được biến thiên pose/ánh sáng thực tế, làm tăng tỷ lệ từ chối nhầm khi vận hành.

### Thiết kế mới: enroll theo ô pose có hướng dẫn

**Chia không gian pose thành lưới.** Định nghĩa 5 ô bắt buộc: chính diện, trái ~20°, phải ~20°, ngẩng ~15°, cúi ~15°. Mỗi ô cần 2 mẫu đạt chất lượng. Giao diện hiển thị lưới trực quan, ô đã thu chuyển màu xanh, mũi tên chỉ hướng ô kế tiếp. Người dùng biết chính xác còn phải làm gì và khi nào xong — thay cho thanh đếm `captured 3/8` hiện tại không nói lên điều gì.

**Dedup theo khoảng cách embedding, không theo byte.** Thay `np.allclose` bằng ngưỡng cosine: từ chối mẫu mới nếu cosine với bất kỳ mẫu đã thu vượt 0.98. Đây mới thực sự đảm bảo tính đa dạng.

**Phản hồi chất lượng theo thời gian thực.** Hiện `quality.reason` chỉ hiện chuỗi kỹ thuật như `face_too_blurry`. Đổi sang thông điệp hành động: "Ảnh bị mờ — giữ yên đầu", "Khuôn mặt quá nhỏ — tiến lại gần hơn", "Thiếu sáng — bật thêm đèn". Bổ sung kiểm tra độ sáng và độ tương phản vào `QualityGate` (hiện chưa có, đây là nguyên nhân phổ biến nhất khiến template kém chất lượng).

**Xác thực chéo trước khi lưu.** Sau khi thu đủ mẫu, so toàn bộ mẫu với template của tất cả người đã enroll. Nếu khớp với người khác vượt ngưỡng, từ chối và cảnh báo — đây chính là lớp chặn identity poisoning ở C2. Đồng thời kiểm tra tính nhất quán nội bộ: nếu các mẫu vừa thu không đồng nhất với nhau (cosine trung bình dưới ~0.6), nhiều khả năng có người khác lọt vào khung hình giữa chừng — huỷ toàn bộ.

**Bắt buộc liveness trong enroll.** Chạy pose challenge trong lúc thu mẫu, và bổ sung kiểm tra PAD thụ động (Phần 4). Không lưu template nào nếu liveness không đạt.

**Chuyển từ N profile row sang một profile gộp.** Thay vì 8 row rời rạc, lưu một profile chứa tập centroid theo cụm pose. Việc này giải quyết triệt để H1 ở tầng dữ liệu, giảm chi phí so khớp, và làm ngữ nghĩa của "template của một người" trở nên rõ ràng.

**Preview và xác nhận.** Trước khi ghi DB, hiển thị các mẫu đã thu kèm điểm chất lượng, cho người vận hành xác nhận hoặc chụp lại. Kèm lệnh `face-access enroll --dry-run` để thử mà không ghi.

### Ước lượng

Khoảng 4–5 ngày, phụ thuộc vào việc có làm giao diện lưới bằng OpenCV hay dựng web UI riêng.

---

## Phần 4 — Bổ sung các lớp ML nâng cao bảo mật

Xếp theo tỷ lệ giá trị bảo mật trên chi phí triển khai.

### Lớp 1 — PAD thụ động (ưu tiên cao nhất)

Đây là lỗ hổng lớn nhất còn lại của hệ thống và `docs/SECURITY.md:30` đã thừa nhận điều đó. Pose challenge hiện tại bị đánh bại bởi video phát lại.

Triển khai: tích hợp một model anti-spoofing hai nhánh chạy trên ONNX Runtime (đã có sẵn trong dependency). Hai ứng viên mã nguồn mở phù hợp thiết bị biên: **MiniFASNet** (Silent-Face-Anti-Spoofing của MiniVision, ~2MB, đã có sẵn bản ONNX, chạy được trên CPU ở thời gian thực) và **DeepPixBiS** (giám sát theo pixel, chính xác hơn nhưng nặng hơn). Đề xuất bắt đầu với MiniFASNet vì đường triển khai ngắn nhất.

Chạy PAD trên vùng khuôn mặt đã cắt, kết hợp điểm số theo thời gian giống cơ chế `TemporalConsensus` hiện có. Chỉ khi PAD vượt ngưỡng mới đặt `liveness_security = "pad"` — `AuthorizationPolicy` dùng `require_pad_for_assertion` để chặn phát factor khi thiếu đúng tín hiệu này.

Cần đo và công bố APCER/BPCER trên bộ test riêng của bạn trước khi bật `face_assertion_enabled`.

### Lớp 2 — Phát hiện tấn công phát lại và deepfake

Bổ sung hai tín hiệu bổ trợ cho PAD:

**Phân tích moiré và texture màn hình** — phát hiện ảnh chụp lại từ màn hình bằng đặc trưng tần số (FFT trên vùng khuôn mặt). Rẻ về tính toán, chặn được lớp tấn công phổ biến nhất.

**Kiểm tra nhất quán hình học 3D** — tận dụng chính bản dựng 3D dày đặc mà 3DDFA_V2 đã sinh ra trong pipeline hiện tại. Khuôn mặt thật là một bề mặt cong; ảnh in và màn hình phát lại là mặt phẳng, nên phân bố độ sâu của các đỉnh mesh bị dẹt bất thường và phần dư khi khớp mô hình biến thiên rất ít khi đầu chuyển động vi mô qua vài frame liên tiếp. Đo độ phân tán độ sâu cộng với biến thiên của phần dư theo thời gian là đủ để tách hai trường hợp này.

Ưu điểm lớn nhất là chi phí bằng không về mặt model: không tải thêm trọng số, không thêm thời gian suy luận đáng kể, chỉ đọc lại đầu ra mà `ThreeDdfaEstimator` vốn đã tính. Đây là tín hiệu bổ trợ cho PAD chứ không thay thế — một mặt nạ 3D vẫn vượt qua được kiểm tra này.

### Lớp 3 — Nâng cấp face recognition backbone

SFace (2021) đã cũ so với hiện tại. **ArcFace/AdaFace với backbone ResNet100** cho độ chính xác cao hơn đáng kể, đặc biệt ở điều kiện ánh sáng khó và góc nghiêng lớn. Có sẵn bản ONNX từ InsightFace model zoo.

Nếu nâng cấp, thiết kế DB hiện tại đã hỗ trợ tốt: cột `model_name`/`model_version` cùng AAD ràng buộc theo model cho phép chạy song song hai model trong giai đoạn chuyển đổi. Cần enroll lại toàn bộ vì embedding không tương thích giữa các model.

### Lớp 4 — Chống tấn công đối kháng và bất thường

**Phát hiện adversarial patch** — kiểm tra các mẫu nhiễu tần số cao bất thường trên vùng khuôn mặt, chặn kính/miếng dán in hoa văn đối kháng.

**Phát hiện bất thường hành vi** — một model nhẹ (Isolation Forest hoặc autoencoder) học phân bố bình thường của điểm khớp, thời điểm ra vào, và camera sử dụng cho từng người. Cảnh báo khi có sai lệch: nhân viên hành chính bỗng vào lúc 3 giờ sáng, hoặc điểm khớp của một người đột nhiên tăng vọt lên gần 1.0 (dấu hiệu của tấn công phát lại chính template đã lưu).

**Che khuất và độ đầy đủ khuôn mặt** — phát hiện khẩu trang, kính đen, tay che mặt. Hiện `QualityGate` chỉ kiểm tra pose và độ nét, không phát hiện được các trường hợp này.

### Lớp 5 — Hiệu chỉnh ngưỡng dựa trên dữ liệu

`threshold_calibrated: false` cần được giải quyết bằng quy trình thực tế, không chỉ bằng cách đổi cờ. Xây dựng lệnh `face-access calibrate` thu thập cặp genuine/impostor từ chính tập nhân sự của bạn, vẽ đường cong ROC, và chọn ngưỡng theo mục tiêu FAR (khuyến nghị FAR ≤ 0.1% cho kiểm soát cửa ra vào). Lưu báo cáo hiệu chỉnh kèm ngày tháng và kích thước tập dữ liệu — đây là bằng chứng cần thiết cho bất kỳ đợt kiểm toán an ninh nào.

Cân nhắc ngưỡng thích ứng theo từng người: người có template chất lượng cao được đặt ngưỡng chặt hơn.

### Lộ trình đề xuất cho Phần 4

| Thứ tự | Hạng mục | Thời gian ước tính | Lý do ưu tiên |
|--------|----------|--------------------|----------------|
| 1 | PAD thụ động (MiniFASNet) | 3–4 ngày | Chặn lỗ hổng nghiêm trọng nhất còn lại; policy đã sẵn sàng tích hợp |
| 2 | Hiệu chỉnh ngưỡng | 2 ngày | Điều kiện tiên quyết để cho phép phát Face Assertion |
| 3 | Phát hiện moiré/màn hình | 2 ngày | Chi phí thấp, bổ trợ trực tiếp cho PAD |
| 4 | Nhất quán hình học 3D | 2 ngày | Tái dùng đầu ra 3DDFA sẵn có, không thêm model nào |
| 5 | Phát hiện che khuất khuôn mặt | 1–2 ngày | Cải thiện cả độ chính xác lẫn bảo mật |
| 6 | Nâng cấp lên ArcFace/AdaFace | 3–4 ngày | Cải thiện độ chính xác đáng kể nhưng cần enroll lại |
| 7 | Phát hiện bất thường hành vi | 3 ngày | Lớp phòng vệ chiều sâu, cần dữ liệu lịch sử tích luỹ |

---

## Tổng hợp thứ tự thực hiện

1. **Giai đoạn 0** — ba việc chặn ngay (nửa ngày)
2. **C1** — xác thực API (1 ngày)
3. **H1** — sửa logic margin, có test bao đúng trường hợp nhiều template (1 ngày)
4. **H3** — pin checksum model (nửa ngày)
5. **C2 + Phần 3** — làm lại enroll kèm cross-validation và liveness (4–5 ngày)
6. **H2** — gắn liveness vào danh tính (1–2 ngày)
7. **Phần 4 Lớp 1** — PAD thụ động (3–4 ngày)
8. **Giai đoạn 2** — các mục MEDIUM (2–3 ngày)
9. **Phần 4 Lớp 5** — hiệu chỉnh ngưỡng, sau đó mới cân nhắc bật `face_assertion_enabled` (2 ngày)
10. **Giai đoạn 3 + Phần 4 còn lại** — theo mức độ ưu tiên vận hành

Tổng cho tới thời điểm face node có thể phát Face Assertion một cách có trách nhiệm: khoảng **3–4 tuần**; controller vẫn phải tự áp dụng policy nhiều factor và được kiểm thử phần cứng riêng.
