# Architecture

## Modules

- `camera.py`: webcam, file, or RTSP acquisition with reconnect.
- `uniface_vision.py`: `UniFaceDetector` wraps UniFace's `RetinaFace` (MNet-025) detection + 5-point landmarks and `HeadPose` (MobileNetV2) yaw/pitch/roll into a `FaceGeometry`.
- `quality.py`: minimum face size, pose ranges, crop validation, and Laplacian blur gate.
- `uniface_recognition.py`: `UniFaceRecognizer` wraps UniFace's `ArcFace` (MobileFaceNet) to produce a 512-d L2-normalized embedding via `get_normalized_embedding`.
- `passive_liveness.py`: `PassiveLivenessDetector` runs UniFace's `MiniFASNet` V1SE + V2 ensemble per frame and averages their real-probability into a single `PassiveLivenessResult` (`is_real`, `p_real`).
- `matching.py`: finite-vector validation, L2 normalization, cosine threshold, and best/second-best ambiguity margin.
- `tracking.py`: greedy IoU tracks and per-track temporal consensus.
- `liveness.py`: center-left-right active head-turn challenge. Security level is `challenge_only` until MiniFASNet also passes, at which point the pipeline upgrades it to `pad`.
- `crypto.py`: AES-256-GCM envelope encryption.
- `database.py` / `repository.py`: persons, encrypted biometric profiles, attendance events, revocation and deactivation.
- `authorization.py`: fail-closed, separate attendance and Face Assertion eligibility policy; Face Assertion requires `liveness_security == "pad"` when `require_pad_for_assertion` is set (default).
- `face_assertion.py`: canonical Face Assertion v1 codec, HMAC signing, verification, and replay cache.
- `pipeline.py`: runtime orchestration and preview annotations; owns the `UniFaceDetector` / `UniFaceRecognizer` / `PassiveLivenessDetector` instances.
- `api.py` / `cli.py`: management and local operation.

## Data flow

```text
Frame -> RetinaFace -> HeadPose -> quality -> MiniFASNet (passive PAD) -> ArcFace -> matcher
      -> IoU track -> temporal consensus -> authorization policy
      -> attendance event and, only when MiniFASNet PAD passes, Face Assertion eligibility

Face Assertion -> ESP32 verifies challenge/audience/TTL/replay
               -> controller-local multi-factor policy -> relay decision
```

Each enrolled sample is stored as a separate encrypted profile. Matching chooses the best profile across active people. This preserves pose diversity and avoids assuming that an unvalidated averaged embedding is always superior.

## Failure behavior

- Missing model, key, config, or database: startup fails.
- Camera open/read failure: bounded reconnect, then process exits with an error.
- Invalid or blurry face: frame is rejected.
- No templates, dimension mismatch, low score, or ambiguous score: no identity match.
- Uncalibrated threshold or insufficient liveness: attendance and Face Assertion eligibility fail closed.
- MiniFASNet PAD not passing (or `require_pad_for_assertion` unmet): the face node does not emit a Face Assertion; it never controls the relay directly.
