# Secure Face Access with 3DDFA_V2 — Design

## Scope

Build a production-oriented MVP for Ubuntu 24.04 that reads a laptop webcam now and an ESP32-CAM RTSP stream later. 3DDFA_V2 supplies FaceBoxes detection, sparse 3D landmarks, and head pose. OpenCV SFace supplies face embeddings. The system enrolls people, encrypts biometric templates, performs 1:N matching with temporal consensus, records attendance, and can emit a short-lived Face Assertion for an ESP32 controller without controlling the relay itself.

## Boundaries

- ESP32-CAM only captures and streams frames; no neural inference runs on the microcontroller.
- 3DDFA_V2 is loaded through an adapter and is not copied into application modules.
- Face recognition, persistence, liveness, attendance, and Face Assertion eligibility are independent interfaces.
- Raw enrollment images are not persisted by default.
- Ordinary password hashing is never applied to embeddings because approximate matching requires numeric vectors.

## Pipeline

1. OpenCV acquires a frame from camera index, video file, or RTSP URL with bounded retry and reconnect.
2. FaceBoxes_ONNX detects faces.
3. TDDFA_ONNX regresses 3DMM parameters and reconstructs 68 sparse landmarks.
4. Pose and image quality gates reject unsuitable faces.
5. 3DDFA landmarks are converted to the 15-value FaceDetectorYN result format expected by `cv2.FaceRecognizerSF.alignCrop`.
6. SFace extracts an L2-normalized embedding.
7. The matcher compares it with decrypted in-memory templates using cosine similarity, best-vs-second-best margin, and configured threshold.
8. An IoU tracker and temporal consensus prevent single-frame authorization.
9. Attendance is recorded with cooldown and reason codes.
10. Face Assertion emission remains disabled without production PAD; the ESP32 controller independently owns the final multi-factor and relay decision.

## Security

- AES-256-GCM envelope encryption: random DEK per template, master KEK loaded from a permission-restricted file.
- Separate nonces for template encryption and DEK wrapping; authenticated metadata is used as AAD.
- No model, database, RTSP, template-encryption, or Face Assertion secret is hardcoded.
- Logs exclude raw images, embeddings, and keys.
- Database compromise alone does not expose plaintext templates.
- Deactivated people and revoked templates are excluded.
- Authorization fails closed on missing model, key, database, liveness, stale frame, or uncalibrated production threshold.

## Training Decision

No Kaggle training is required for the first deployment. Use pretrained 3DDFA_V2 and SFace models, enroll local users, and calibrate thresholds with a consented local validation set. Fine-tune or train only if measured false-accept/false-reject or spoofing performance is inadequate. Public identity datasets must not be mixed into the employee database.

## Verification

Unit tests cover encryption round trips and AAD failure, vector validation, matching margin, tracking, temporal consensus, liveness challenge state, and attendance cooldown. Integration validation of 3DDFA_V2 and SFace requires downloaded third-party models and a real camera, so the package includes explicit smoke-test commands rather than claiming those assets were tested offline.
