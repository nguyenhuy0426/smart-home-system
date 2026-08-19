# Verification Status

Verified in the packaging environment on 2026-08-16 (UniFace backend migration):

- Python source compilation with `python3 -m compileall -q src`.
- 76 unit tests covering cryptography, storage, matching, tracking, temporal consensus,
  active liveness state, MiniFASNet passive PAD stub wiring, configuration, authorization,
  and UniFace asset validation.
- CLI parser and help command.

Not verified in the packaging environment:

- Network downloads of the pinned UniFace weights (RetinaFace, ArcFace, MiniFASNet, HeadPose).
- ONNX inference using the downloaded RetinaFace/ArcFace/MiniFASNet/HeadPose files.
- Webcam and ESP32-CAM RTSP behavior.
- Accuracy, FAR/FRR, latency, or production door actuation.
- MiniFASNet PAD accuracy (APCER/BPCER) against real print/replay/mask attacks on target
  hardware — it runs, but has not been measured against this deployment's cameras or
  lighting.

Run `./scripts/smoke_test.sh` after `./scripts/bootstrap_all.sh` on the Ubuntu laptop. Then
perform local threshold calibration before changing `threshold_calibrated` to `true` — this
is mandatory after this migration since ArcFace's 512-d embeddings are not comparable to
the previous SFace 128-d templates, so every identity must be re-enrolled.
