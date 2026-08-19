# Face pipeline validation

Status: **NOT AUTHORIZING**. `MODEL_MANIFEST.json` keeps face unlock disabled
until the exact Raspberry Pi 4 / AOSP Android 15 image passes the calibration
and attack suite below.

The selected lightweight set is YuNet dynamic at a 160x128 tensor (the 160x120
camera content is padded by four pixels at top and bottom), SFace INT8 loaded
only after a stable quality-approved candidate, and Open Model Zoo
`anti-spoof-mn3` invoked for three to five samples over 0.6–1.2 seconds. The PAD
model is MobileNetV3-based, 0.15 GFLOPs and 3.02M parameters. Its published
CelebA-Spoof result is not accepted as deployment evidence for this camera.

## Required physical calibration

- Separate calibration and evaluation subjects/sessions.
- Genuine attempts under day/night/backlight conditions.
- Matte/glossy prints at multiple distances and bends.
- Phone/tablet replay at multiple brightness levels, with still and recorded
  video, followed by the randomized left/right center-turn-return challenge.
- Report APCER and BPCER with sample counts, threshold, model-set hash, build
  fingerprint, CPU/RSS/thermal state, and p50/p95 stage latency.
- Acceptance bounds: APCER <= 5%, BPCER <= 10%, YuNet sustained 10 FPS without
  thermal collapse. Until all pass, no signed grant may be emitted.

No biometric images, face crops, embeddings, PIN digits, Mesh keys, or
challenge nonces belong in this document or logs.
