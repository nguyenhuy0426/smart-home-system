from __future__ import annotations

import cv2
import numpy as np

from face_access.domain import BoundingBox
from face_access.quality import QualityGate
from face_access.uniface_vision import FaceGeometry


def _gate() -> QualityGate:
    return QualityGate(
        min_face_size=20,
        max_abs_yaw=35.0,
        max_abs_pitch=25.0,
        max_abs_roll=25.0,
        blur_variance_threshold=0.02,
        min_face_brightness=45.0,
        max_face_brightness=210.0,
        min_face_contrast=20.0,
    )


def _geometry(size: float = 64.0) -> FaceGeometry:
    return FaceGeometry(
        box=BoundingBox(0.0, 0.0, size, size),
        landmarks=np.zeros((3, 68), dtype=np.float32),
        yaw_deg=0.0,
        pitch_deg=0.0,
        roll_deg=0.0,
    )


def test_quality_gate_rejects_underexposed_face() -> None:
    frame = np.zeros((64, 64, 3), dtype=np.uint8)

    result = _gate().evaluate(frame, _geometry())

    assert result.passed is False
    assert result.reason == "face_underexposed"


def test_quality_gate_rejects_overexposed_face() -> None:
    frame = np.full((64, 64, 3), 255, dtype=np.uint8)

    result = _gate().evaluate(frame, _geometry())

    assert result.passed is False
    assert result.reason == "face_overexposed"


def test_quality_gate_rejects_low_contrast_face() -> None:
    frame = np.full((64, 64, 3), 128, dtype=np.uint8)

    result = _gate().evaluate(frame, _geometry())

    assert result.passed is False
    assert result.reason == "face_low_contrast"


def test_quality_gate_accepts_well_exposed_sharp_face() -> None:
    checker = np.indices((64, 64)).sum(axis=0) % 2
    gray = np.where(checker == 0, 60, 190).astype(np.uint8)
    frame = np.repeat(gray[:, :, np.newaxis], 3, axis=2)

    result = _gate().evaluate(frame, _geometry())

    assert result.passed is True
    assert result.reason == "quality_passed"


def test_quality_gate_accepts_dark_but_sharp_face() -> None:
    """A dim, low-frequency-but-genuinely-sharp face must not be rejected as blurry.

    Raw Laplacian variance scales with illumination gain, so a fixed raw threshold
    (e.g. the old default of 50.0) rejects dark-but-in-focus frames as "too blurry"
    even though nothing is actually out of focus. This reproduces that scenario with
    a large-scale sharp edge (single cross split) at low brightness: raw variance
    falls below the old threshold while the illumination-normalized metric
    (raw_variance / (contrast**2 + 1)) correctly stays well above the new threshold.
    """
    size = 300
    block = (np.indices((size, size)) // (size // 2)).sum(axis=0) % 2
    gray = np.where(block == 0, 30, 90).astype(np.uint8)
    raw_laplacian_var = float(cv2.Laplacian(gray, cv2.CV_64F).var())
    assert raw_laplacian_var < 50.0, "fixture must reproduce the old raw-threshold false rejection"
    frame = np.repeat(gray[:, :, np.newaxis], 3, axis=2)

    result = _gate().evaluate(frame, _geometry(size=float(size)))

    assert result.passed is True
    assert result.reason == "quality_passed"


def test_quality_gate_still_rejects_genuinely_blurred_face() -> None:
    size = 300
    block = (np.indices((size, size)) // (size // 2)).sum(axis=0) % 2
    gray = np.where(block == 0, 30, 90).astype(np.uint8)
    blurred = cv2.GaussianBlur(gray, (31, 31), 12)
    frame = np.repeat(blurred[:, :, np.newaxis], 3, axis=2)

    result = _gate().evaluate(frame, _geometry(size=float(size)))

    assert result.passed is False
    assert result.reason == "face_too_blurry"
