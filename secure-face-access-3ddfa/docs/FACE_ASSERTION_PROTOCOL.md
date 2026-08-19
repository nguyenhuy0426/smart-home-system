# Face Assertion Protocol v1

## Mục tiêu và ranh giới tin cậy

Face Assertion là bằng chứng ngắn hạn rằng face node đã chấp nhận một identity
cho đúng challenge của một ESP32 controller. Assertion chỉ là một factor đầu
vào. Nó không phải lệnh mở cửa, không chứa thời lượng relay và không cho face
node quyền điều khiển relay.

ESP32 controller là nơi duy nhất:

- giữ state challenge;
- verify Face Assertion;
- kết hợp face với RFID, fingerprint và/hoặc PIN theo policy cục bộ;
- kiểm tra các factor thuộc cùng subject;
- ghi audit cuối cùng;
- điều khiển relay.

Pipeline hiện chưa được phép phát assertion vì chưa tích hợp production passive
PAD. Pose challenge có thể dùng cho attendance nhưng không được gắn
pad_result=passed.

## Điều kiện trước khi tích hợp

Face node chỉ được ký khi đồng thời thỏa:

1. Match được aggregate theo max-template-per-identity.
2. Cosine threshold và second-best margin khớp calibration artifact đã pin.
3. Temporal consensus thuộc cùng identity và cùng track.
4. Production passive PAD trả về pass.
5. Controller challenge còn active.
6. face_assertion_enabled được bật.

Thiếu một điều kiện phải fail closed và không sinh token.

## Challenge do ESP32 tạo

Controller tạo ít nhất 16 byte ngẫu nhiên bằng CSPRNG của ESP-IDF
(esp_fill_random), encode base64url không padding và dùng làm challenge_id.

- Chỉ giữ challenge trong RAM.
- Challenge gắn với đúng controller ID và đúng authentication transaction.
- Mỗi transaction có challenge mới.
- Chỉ một assertion được consume cho một challenge.
- Hủy challenge khi timeout, reboot, factor thất bại hoặc transaction kết thúc.
- Không tái sử dụng challenge sau reboot.

Controller phải có UTC đáng tin cậy trước khi chấp nhận assertion. Với ESP-IDF,
đồng bộ SNTP qua mạng tin cậy và giữ trạng thái time-synchronized; khi clock
chưa hợp lệ thì từ chối. Đồng thời giới hạn tuổi challenge bằng monotonic timer
để một lần chỉnh clock không kéo dài transaction.

## Wire envelope

Token là ASCII:

    fa1.BASE64URL(payload_json_bytes).BASE64URL(hmac_sha256)

Signature được tính trên đúng byte ASCII:

    fa1.BASE64URL(payload_json_bytes)

Payload JSON do signer serialize với key sort tăng dần, separator không có
whitespace và ASCII escaping. Verifier phải xác minh chữ ký trên payload segment
nhận được; không parse rồi serialize lại trước khi verify.

Prefix fa1 và trường version đều nằm trong phần được ký. Verifier không được
fallback sang phiên bản cũ hoặc thuật toán khác.

## Payload bắt buộc

| Trường | Kiểu/ràng buộc | Ý nghĩa |
|---|---|---|
| version | integer, bằng 1 | Schema version |
| assertion_id | canonical lowercase UUID | Replay identifier |
| challenge_id | base64url, tối thiểu 128 bit | Bind transaction của controller |
| issuer_id | identifier | Face node đã provision |
| audience_controller_id | identifier | Controller duy nhất được nhận |
| subject_id | identifier | Identity đã match |
| camera_id | identifier | Nguồn camera |
| issued_at_epoch | positive integer | UTC seconds |
| expires_at_epoch | integer | Lớn hơn issued_at, TTL tối đa 5 giây |
| factor | chuỗi face | Factor type cố định |
| result | chuỗi accepted | Chỉ assertion accepted mới hợp lệ |
| score_ppm | integer 0..1000000 | Cosine score nhân 1e6 |
| model_name | identifier | Tên embedding model |
| model_version | identifier | Phiên bản embedding model |
| model_sha256 | 64 lowercase hex | Hash model thật |
| aggregation | max_template_per_identity | Matching semantics |
| calibration_id | canonical lowercase UUID | Artifact calibration đã duyệt |
| pad_provider | identifier | Production PAD implementation |
| pad_version | identifier | PAD model/version |
| pad_result | chuỗi passed | Không chấp nhận not_run/failed |
| key_id | identifier | Chọn key đang active |

Schema là closed-world: thiếu hoặc thừa field đều bị từ chối. score_ppm là
integer để tránh khác biệt canonical float giữa Python và firmware.

## Verification order trên ESP32

Controller phải thực hiện theo thứ tự fail-closed:

1. Giới hạn kích thước token (v1 dùng tối đa 8192 byte) và đúng ba segment.
2. Yêu cầu prefix fa1; không downgrade.
3. Base64url decode canonical và giới hạn payload trước khi parse JSON.
4. Parse closed-world schema, type và range.
5. Lấy key bằng key_id từ allowlist; unknown key bị từ chối.
6. Tính HMAC-SHA256 trên exact signing input và constant-time compare.
7. So khớp issuer_id và audience_controller_id đã provision.
8. Constant-time compare challenge_id với challenge active.
9. Kiểm tra issued-at, expiry, TTL tối đa và clock skew tối đa 2 giây.
10. Kiểm tra model_sha256 và calibration_id trong allowlist đã deploy.
11. Yêu cầu factor=face, result=accepted, pad_result=passed và aggregation đúng.
12. Kiểm tra assertion_id chưa nằm trong replay cache.
13. Atomically consume challenge và thêm assertion_id vào replay cache.
14. Bind subject_id với các factor RFID/fingerprint/PIN của cùng transaction.
15. Chạy policy cục bộ; chỉ lúc này controller mới có thể kích relay.

Không log token, subject_id đầy đủ, secret hoặc PIN. Audit nên lưu assertion_id,
policy ID, factor types, kết quả và reason code đã giảm dữ liệu.

## Replay cache

Replay cache phải thread-safe và bounded. Entry được giữ ít nhất đến expiry.
Nếu cache đầy khi các entry vẫn active, từ chối assertion mới; không evict entry
active để tạo cửa sổ replay.

Challenge consumption là lớp chống replay chính, assertion_id cache là lớp thứ
hai. Nếu controller reboot, toàn bộ challenge cũ mất hiệu lực nên token cũ
không thể bind vào transaction mới.

## Key handling và rotation

- Dùng secret riêng cho từng controller, tối thiểu 32 byte ngẫu nhiên.
- Không dùng master key AES-GCM của biometric template làm assertion key.
- Face node chỉ load secret từ secret store/file permission nghiêm ngặt.
- ESP32 lưu secret trong NVS bảo vệ; production bật Secure Boot và Flash Encryption.
- Mỗi key có key_id. Khi rotate, controller có thể giữ current và previous key
  trong một overlap window ngắn; xóa previous key sau deadline.
- Không nhận key_id từ mạng để tự tải key.

HMAC là lựa chọn production-ready cho liên kết đã provision này, nhưng controller
có secret nên về mặt mật mã có khả năng forge. Nếu controller bị compromise,
coi door đó bị compromise và rotate key của riêng controller; không dùng chung
một secret cho mọi cửa.

## Transport

Protocol token không phụ thuộc transport. Khi truyền qua LAN:

- dùng TLS 1.2+;
- controller xác minh certificate/hostname của face node hoặc pin public key;
- ưu tiên mutual TLS nếu provisioning cho phép;
- giới hạn request size, timeout và số kết nối;
- không đặt token trong URL/query string;
- không expose service ra Internet.

HMAC bảo vệ authenticity/integrity của token nhưng không mã hóa subject_id.
TLS vẫn bắt buộc để bảo vệ dữ liệu cá nhân và challenge metadata.

## Local multi-factor policy

Repository này không áp đặt tổ hợp factor cụ thể. ESP32 phải có policy ID/version
được provision cục bộ. Dù policy yêu cầu face+RFID, face+fingerprint hay tổ hợp
khác, controller phải bảo đảm mọi factor map về cùng subject_id. Không được ghép
face của người A với thẻ hoặc fingerprint của người B.

Mất kết nối face node không được biến thành fail-open. Controller vẫn có thể có
emergency policy riêng, nhưng policy đó phải explicit, auditable và không được
ngụy trang thành Face Assertion hợp lệ.

## Python reference

Reference codec nằm tại src/face_access/face_assertion.py:

- FaceAssertionClaims;
- sign_face_assertion;
- FaceAssertionVerifier;
- AssertionReplayCache.

Verifier Python được dùng để khóa contract và security tests. Firmware ESP-IDF
phải dùng cùng test vectors trước khi tích hợp thật. Không copy secret production
vào unit test vector.

Golden test vector liên ngôn ngữ đã được khóa tại
`docs/face_assertion_v1_test_vector.json`. Fixture chứa claims canonical, secret
chỉ dành cho test và token `fa1` kỳ vọng; test
`test_face_assertion_cross_language_golden_vector` xác minh cả byte-for-byte
signing lẫn verification. Mọi implementation ESP-IDF phải chạy cùng fixture này
trước khi tích hợp với controller.

## Trạng thái tích hợp

Đã có:

- schema v1;
- HMAC-SHA256 exact-byte signing;
- chống downgrade;
- challenge/audience binding;
- model và calibration allowlist;
- TTL/clock-skew checks;
- replay cache bounded/thread-safe;
- tamper/replay/expiry/downgrade/PAD security tests.
- cross-language golden test vector và Python conformance test.

Chưa có:

- production passive PAD;
- transport endpoint;
- ESP-IDF verifier;
- hardware proof với relay.

Do đó face pipeline hiện chỉ báo face factor eligible trong nội bộ policy; nó
không emit token và không mở cửa.
