from __future__ import annotations

from dataclasses import dataclass
from pathlib import Path
from typing import Iterable

import numpy as np
from uniface import HeadPose, RetinaFace
from uniface.constants import HeadPoseWeights, RetinaFaceWeights

from .domain import BoundingBox

DETECTION_MODEL_FILENAME = "retinaface_mnet025.onnx"
HEADPOSE_MODEL_FILENAME = "headpose_mobilenetv2.onnx"


@dataclass(frozen=True, slots=True)
class FaceGeometry:
    box: BoundingBox
    landmarks: np.ndarray
    yaw_deg: float
    pitch_deg: float
    roll_deg: float


def validate_uniface_assets(cache_dir: Path, required_files: Iterable[str]) -> list[str]:
    resolved = cache_dir.expanduser().resolve()
    missing = [resolved / name for name in required_files if not (resolved / name).is_file()]
    return [str(path) for path in missing]


class UniFaceDetector:
    def __init__(
        self,
        *,
        confidence_threshold: float = 0.5,
        nms_threshold: float = 0.4,
        providers: list[str] | None = None,
    ) -> None:
        self._detector = RetinaFace(
            model_name=RetinaFaceWeights.MNET_025,
            confidence_threshold=confidence_threshold,
            nms_threshold=nms_threshold,
            providers=providers,
        )
        self._headpose = HeadPose(model_name=HeadPoseWeights.MOBILENET_V2, providers=providers)

    def analyze(self, frame_bgr: np.ndarray) -> list[FaceGeometry]:
        if frame_bgr is None or frame_bgr.ndim != 3 or frame_bgr.shape[2] != 3:
            raise ValueError("frame must be a BGR HxWx3 image")
        frame_h, frame_w = frame_bgr.shape[:2]
        faces = self._detector.detect(frame_bgr)
        output: list[FaceGeometry] = []
        for face in faces:
            x1, y1, x2, y2 = map(float, face.bbox)
            crop_x1 = max(0, int(x1))
            crop_y1 = max(0, int(y1))
            crop_x2 = min(frame_w, int(x2))
            crop_y2 = min(frame_h, int(y2))
            if crop_x2 <= crop_x1 or crop_y2 <= crop_y1:
                continue
            face_crop = frame_bgr[crop_y1:crop_y2, crop_x1:crop_x2]
            pose = self._headpose.estimate(face_crop)
            output.append(
                FaceGeometry(
                    box=BoundingBox(
                        x1, y1, max(0.0, x2 - x1), max(0.0, y2 - y1), float(face.confidence)
                    ),
                    landmarks=np.asarray(face.landmarks, dtype=np.float32),
                    yaw_deg=float(pose.yaw),
                    pitch_deg=float(pose.pitch),
                    roll_deg=float(pose.roll),
                )
            )
        return output
