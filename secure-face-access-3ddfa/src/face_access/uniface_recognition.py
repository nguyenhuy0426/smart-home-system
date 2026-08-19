from __future__ import annotations

import numpy as np
from uniface import ArcFace
from uniface.constants import ArcFaceWeights

from .domain import BoundingBox

RECOGNITION_MODEL_FILENAME = "arcface_mnet.onnx"


class UniFaceRecognizer:
    def __init__(self, *, providers: list[str] | None = None) -> None:
        self._model = ArcFace(model_name=ArcFaceWeights.MNET, providers=providers)

    def extract(self, frame_bgr: np.ndarray, box: BoundingBox, landmarks: np.ndarray) -> np.ndarray:
        if frame_bgr is None or frame_bgr.ndim != 3 or frame_bgr.shape[2] != 3:
            raise ValueError("frame must be a BGR HxWx3 image")
        del box  # ArcFace alignment only needs full-image-coordinate landmarks.
        return self._model.get_normalized_embedding(frame_bgr, landmarks)
