# Third-Party Notices

This ZIP does not include third-party model binaries.

## UniFace

- Repository: https://github.com/yakhyo/uniface
- Package license: MIT (see `uniface` package `LICENSE` in the installed distribution).
- Provides the `RetinaFace`, `ArcFace`, `MiniFASNet`, and `HeadPose` runtime wrappers used
  by this project (`src/face_access/uniface_vision.py`, `uniface_recognition.py`,
  `passive_liveness.py`). `uniface.download_models()` fetches the pinned ONNX weights from
  UniFace's release assets at bootstrap time (`scripts/download_uniface_models.py`); they
  are not bundled with this repository.
- The individual model weights (RetinaFace/MNet-025, ArcFace/MobileFaceNet, MiniFASNet
  V1SE + V2, HeadPose/MobileNetV2) are re-hosted by the UniFace project from their own
  upstream training sources. Review UniFace's repository for the license and provenance
  of each specific weight file before commercial or production deployment — this has not
  been independently re-verified for this project.

## ONNX Runtime, OpenCV, FastAPI, SQLAlchemy and cryptography

Each dependency remains subject to its own license. Review model weights, datasets and dependency licenses for your deployment and commercial-use context.
