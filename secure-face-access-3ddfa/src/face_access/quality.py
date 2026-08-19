from __future__ import annotations

from dataclasses import dataclass

import cv2
import numpy as np

from .uniface_vision import FaceGeometry

_BLUR_NORMALIZATION_EPS = 1.0


@dataclass(frozen=True, slots=True)
class QualityResult:
    passed: bool
    reason: str
    blur_variance: float


class QualityGate:
    def __init__(
        self,
        *,
        min_face_size: int,
        max_abs_yaw: float,
        max_abs_pitch: float,
        max_abs_roll: float,
        blur_variance_threshold: float,
        min_face_brightness: float,
        max_face_brightness: float,
        min_face_contrast: float,
    ) -> None:
        self.min_face_size = min_face_size
        self.max_abs_yaw = max_abs_yaw
        self.max_abs_pitch = max_abs_pitch
        self.max_abs_roll = max_abs_roll
        self.blur_variance_threshold = blur_variance_threshold
        self.min_face_brightness = min_face_brightness
        self.max_face_brightness = max_face_brightness
        self.min_face_contrast = min_face_contrast

    def evaluate(self, frame_bgr: np.ndarray, geometry: FaceGeometry) -> QualityResult:
        box = geometry.box
        if min(box.width, box.height) < self.min_face_size:
            return QualityResult(False, "face_too_small", 0.0)
        if abs(geometry.yaw_deg) > self.max_abs_yaw:
            return QualityResult(False, "yaw_out_of_range", 0.0)
        if abs(geometry.pitch_deg) > self.max_abs_pitch:
            return QualityResult(False, "pitch_out_of_range", 0.0)
        if abs(geometry.roll_deg) > self.max_abs_roll:
            return QualityResult(False, "roll_out_of_range", 0.0)
        height, width = frame_bgr.shape[:2]
        x1 = max(0, min(width, int(box.x)))
        y1 = max(0, min(height, int(box.y)))
        x2 = max(0, min(width, int(box.x2)))
        y2 = max(0, min(height, int(box.y2)))
        if x2 <= x1 or y2 <= y1:
            return QualityResult(False, "invalid_face_crop", 0.0)
        crop = frame_bgr[y1:y2, x1:x2]
        gray = cv2.cvtColor(crop, cv2.COLOR_BGR2GRAY)
        brightness = float(np.mean(gray))
        if not np.isfinite(brightness) or brightness < self.min_face_brightness:
            return QualityResult(False, "face_underexposed", 0.0)
        if brightness > self.max_face_brightness:
            return QualityResult(False, "face_overexposed", 0.0)
        contrast = float(np.std(gray))
        if not np.isfinite(contrast) or contrast < self.min_face_contrast:
            return QualityResult(False, "face_low_contrast", 0.0)
        raw_laplacian_var = float(cv2.Laplacian(gray, cv2.CV_64F).var())
        # Raw Laplacian variance scales with illumination gain (lapvar ~ gain^2),
        # so a dark-but-sharp face reads as "blurry" under a fixed threshold.
        # Dividing by contrast^2 (contrast ~ gain) makes the metric illumination-invariant.
        blur_variance = raw_laplacian_var / (contrast**2 + _BLUR_NORMALIZATION_EPS)
        if not np.isfinite(blur_variance) or blur_variance < self.blur_variance_threshold:
            return QualityResult(False, "face_too_blurry", blur_variance)
        return QualityResult(True, "quality_passed", blur_variance)
