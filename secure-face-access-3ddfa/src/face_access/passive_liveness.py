from __future__ import annotations

from dataclasses import dataclass

import numpy as np
from uniface import MiniFASNet
from uniface.constants import MiniFASNetWeights

from .domain import BoundingBox

SPOOF_V1SE_MODEL_FILENAME = "minifasnet_v1se.onnx"
SPOOF_V2_MODEL_FILENAME = "minifasnet_v2.onnx"


@dataclass(frozen=True, slots=True)
class PassiveLivenessResult:
    is_real: bool
    p_real: float


class PassiveLivenessDetector:
    def __init__(self, *, real_threshold: float = 0.85, providers: list[str] | None = None) -> None:
        self._real_threshold = real_threshold
        self._v1se = MiniFASNet(model_name=MiniFASNetWeights.V1SE, providers=providers)
        self._v2 = MiniFASNet(model_name=MiniFASNetWeights.V2, providers=providers)

    def predict(self, frame_bgr: np.ndarray, box: BoundingBox) -> PassiveLivenessResult:
        if frame_bgr is None or frame_bgr.ndim != 3 or frame_bgr.shape[2] != 3:
            raise ValueError("frame must be a BGR HxWx3 image")
        bbox = np.array([box.x, box.y, box.x2, box.y2], dtype=np.float32)
        results = (self._v1se.predict(frame_bgr, bbox), self._v2.predict(frame_bgr, bbox))
        p_real_values = [r.confidence if r.is_real else (1.0 - r.confidence) for r in results]
        p_real = sum(p_real_values) / len(p_real_values)
        return PassiveLivenessResult(is_real=p_real >= self._real_threshold, p_real=p_real)
