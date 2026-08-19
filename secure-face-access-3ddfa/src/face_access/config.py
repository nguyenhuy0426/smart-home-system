from __future__ import annotations

from dataclasses import dataclass, replace
import hmac
import math
import os
from pathlib import Path
from typing import Any

import yaml

from .calibration import IDENTITY_AGGREGATION, file_sha256, load_calibration_artifact

# Below this similarity a "match" carries almost no identity evidence, so the system
# refuses to start rather than silently behaving as an always-open door.
MIN_COSINE_THRESHOLD = 0.25


@dataclass(frozen=True, slots=True)
class CameraConfig:
    source: str
    camera_id: str = "camera-1"
    width: int = 1280
    height: int = 720
    reconnect_delay_seconds: float = 2.0


@dataclass(frozen=True, slots=True)
class UniFaceConfig:
    cache_dir: Path
    pad_real_threshold: float = 0.85


@dataclass(frozen=True, slots=True)
class RecognitionConfig:
    model_path: Path
    model_name: str = "arcface"
    model_version: str = "w600k_mbf"
    # Placeholder pending real calibration against the deployment population;
    # not an OpenCV-Zoo-style reference value like the old SFace default was.
    cosine_threshold: float = 0.40
    second_best_margin: float = 0.05
    threshold_calibrated: bool = False
    calibration_file: Path | None = None
    calibration_sha256: str | None = None
    calibration_id: str | None = None
    temporal_window: int = 5
    temporal_hits: int = 3
    min_face_size: int = 96
    max_abs_yaw: float = 35.0
    max_abs_pitch: float = 25.0
    max_abs_roll: float = 25.0
    blur_variance_threshold: float = 0.02
    min_face_brightness: float = 45.0
    max_face_brightness: float = 210.0
    min_face_contrast: float = 20.0
    enrollment_center_abs_yaw: float = 10.0
    enrollment_side_yaw: float = 15.0
    enrollment_min_yaw_span: float = 30.0


@dataclass(frozen=True, slots=True)
class SecurityConfig:
    master_key_file: Path
    require_private_key_permissions: bool = True
    model_checksum_file: Path | None = None


@dataclass(frozen=True, slots=True)
class DatabaseConfig:
    url: str


@dataclass(frozen=True, slots=True)
class AuthorizationConfig:
    attendance_cooldown_seconds: int = 60
    face_assertion_enabled: bool = False
    require_pad_for_assertion: bool = True


@dataclass(frozen=True, slots=True)
class AppConfig:
    camera: CameraConfig
    uniface: UniFaceConfig
    recognition: RecognitionConfig
    security: SecurityConfig
    database: DatabaseConfig
    authorization: AuthorizationConfig
    # Directory the config file lives in. Checksum manifest entries are relative to it.
    project_root: Path = Path(".")


def _mapping(data: dict[str, Any], key: str) -> dict[str, Any]:
    value = data.get(key, {})
    if not isinstance(value, dict):
        raise ValueError(f"{key} must be a mapping")
    return value


def _resolve(base: Path, value: str) -> Path:
    path = Path(value).expanduser()
    return path.resolve() if path.is_absolute() else (base / path).resolve()


def _boolean(data: dict[str, Any], key: str, default: bool) -> bool:
    value = data.get(key, default)
    if not isinstance(value, bool):
        raise ValueError(f"{key} must be a boolean")
    return value


def load_config(path: Path) -> AppConfig:
    config_path = path.expanduser().resolve()
    raw = yaml.safe_load(config_path.read_text(encoding="utf-8"))
    if not isinstance(raw, dict):
        raise ValueError("configuration root must be a mapping")
    base = config_path.parent
    camera_raw = _mapping(raw, "camera")
    uniface_raw = _mapping(raw, "uniface")
    recognition_raw = _mapping(raw, "recognition")
    security_raw = _mapping(raw, "security")
    database_raw = _mapping(raw, "database")
    authorization_raw = _mapping(raw, "authorization")

    camera = CameraConfig(
        source=os.environ.get("FACE_ACCESS_CAMERA_SOURCE", str(camera_raw.get("source", "0"))),
        camera_id=str(camera_raw.get("camera_id", "camera-1")),
        width=int(camera_raw.get("width", 1280)),
        height=int(camera_raw.get("height", 720)),
        reconnect_delay_seconds=float(camera_raw.get("reconnect_delay_seconds", 2.0)),
    )
    uniface = UniFaceConfig(
        cache_dir=_resolve(base, str(uniface_raw.get("cache_dir", "models/uniface_cache"))),
        pad_real_threshold=float(uniface_raw.get("pad_real_threshold", 0.85)),
    )
    calibration_value = recognition_raw.get("calibration_file")
    calibration_file = (
        _resolve(base, str(calibration_value)) if calibration_value is not None else None
    )
    recognition = RecognitionConfig(
        model_path=_resolve(base, os.environ.get("FACE_ACCESS_RECOGNITION_MODEL", str(recognition_raw.get("model_path", "models/uniface_cache/arcface_mnet.onnx")))),
        model_name=str(recognition_raw.get("model_name", "arcface")),
        model_version=str(recognition_raw.get("model_version", "w600k_mbf")),
        cosine_threshold=float(recognition_raw.get("cosine_threshold", 0.40)),
        second_best_margin=float(recognition_raw.get("second_best_margin", 0.05)),
        threshold_calibrated=_boolean(recognition_raw, "threshold_calibrated", False),
        calibration_file=calibration_file,
        calibration_sha256=recognition_raw.get("calibration_sha256"),
        temporal_window=int(recognition_raw.get("temporal_window", 5)),
        temporal_hits=int(recognition_raw.get("temporal_hits", 3)),
        min_face_size=int(recognition_raw.get("min_face_size", 96)),
        max_abs_yaw=float(recognition_raw.get("max_abs_yaw", 35.0)),
        max_abs_pitch=float(recognition_raw.get("max_abs_pitch", 25.0)),
        max_abs_roll=float(recognition_raw.get("max_abs_roll", 25.0)),
        blur_variance_threshold=float(recognition_raw.get("blur_variance_threshold", 0.02)),
        min_face_brightness=float(recognition_raw.get("min_face_brightness", 45.0)),
        max_face_brightness=float(recognition_raw.get("max_face_brightness", 210.0)),
        min_face_contrast=float(recognition_raw.get("min_face_contrast", 20.0)),
        enrollment_center_abs_yaw=float(recognition_raw.get("enrollment_center_abs_yaw", 10.0)),
        enrollment_side_yaw=float(recognition_raw.get("enrollment_side_yaw", 15.0)),
        enrollment_min_yaw_span=float(recognition_raw.get("enrollment_min_yaw_span", 30.0)),
    )
    if recognition.temporal_hits <= 0 or recognition.temporal_hits > recognition.temporal_window:
        raise ValueError("temporal_hits must be in [1, temporal_window]")
    if recognition.cosine_threshold < MIN_COSINE_THRESHOLD:
        raise ValueError(
            f"cosine_threshold must be at least {MIN_COSINE_THRESHOLD}, "
            f"got {recognition.cosine_threshold}"
        )
    if not (
        0.0
        <= recognition.enrollment_center_abs_yaw
        < recognition.enrollment_side_yaw
    ):
        raise ValueError("enrollment_center_abs_yaw must be less than enrollment_side_yaw")
    if recognition.enrollment_min_yaw_span <= 0.0:
        raise ValueError("enrollment_min_yaw_span must be positive")
    if not (
        0.0
        <= recognition.min_face_brightness
        < recognition.max_face_brightness
        <= 255.0
    ):
        raise ValueError("face brightness bounds must satisfy 0 <= min < max <= 255")
    if recognition.min_face_contrast < 0.0:
        raise ValueError("min_face_contrast must be non-negative")
    if recognition.threshold_calibrated:
        if recognition.calibration_file is None or not recognition.calibration_sha256:
            raise ValueError(
                "threshold_calibrated requires calibration_file and calibration_sha256"
            )
        expected_calibration_sha256 = str(recognition.calibration_sha256)
        actual_calibration_sha256 = file_sha256(recognition.calibration_file)
        if not hmac.compare_digest(actual_calibration_sha256, expected_calibration_sha256):
            raise ValueError("calibration artifact checksum mismatch")
        artifact = load_calibration_artifact(recognition.calibration_file)
        actual_model_sha256 = file_sha256(recognition.model_path)
        bindings_match = (
            artifact.model_name == recognition.model_name
            and artifact.model_version == recognition.model_version
            and hmac.compare_digest(artifact.model_sha256, actual_model_sha256)
            and artifact.aggregation == IDENTITY_AGGREGATION
            and math.isclose(
                artifact.cosine_threshold,
                recognition.cosine_threshold,
                rel_tol=0.0,
                abs_tol=1e-12,
            )
            and math.isclose(
                artifact.second_best_margin,
                recognition.second_best_margin,
                rel_tol=0.0,
                abs_tol=1e-12,
            )
        )
        if not bindings_match:
            raise ValueError(
                "calibration artifact does not match model, aggregation, threshold, or margin"
            )
        recognition = replace(recognition, calibration_id=artifact.calibration_id)
    if camera.width < 0 or camera.height < 0:
        raise ValueError("camera dimensions must be non-negative")

    security = SecurityConfig(
        master_key_file=_resolve(base, os.environ.get("FACE_ACCESS_MASTER_KEY_FILE", str(security_raw.get("master_key_file", "secrets/master_key.b64")))),
        require_private_key_permissions=_boolean(security_raw, "require_private_key_permissions", True),
        model_checksum_file=_resolve(base, str(security_raw.get("model_checksum_file", "models/checksums.sha256"))),
    )
    database = DatabaseConfig(url=os.environ.get("FACE_ACCESS_DATABASE_URL", str(database_raw.get("url", "sqlite:///data/face_access.db"))))
    if _boolean(authorization_raw, "door_actuation_enabled", False):
        raise ValueError(
            "direct door actuation is not supported; enable face_assertion_enabled "
            "and let the ESP32 controller make the final unlock decision"
        )
    authorization = AuthorizationConfig(
        attendance_cooldown_seconds=int(authorization_raw.get("attendance_cooldown_seconds", 60)),
        face_assertion_enabled=_boolean(authorization_raw, "face_assertion_enabled", False),
        require_pad_for_assertion=_boolean(
            authorization_raw, "require_pad_for_assertion", True
        ),
    )
    if authorization.face_assertion_enabled and not recognition.threshold_calibrated:
        raise ValueError(
            "face_assertion_enabled requires a threshold calibrated against "
            "the deployment population"
        )
    return AppConfig(
        camera, uniface, recognition, security, database, authorization, project_root=base
    )
