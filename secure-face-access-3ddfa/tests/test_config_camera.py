from __future__ import annotations

from pathlib import Path

import pytest

from face_access.calibration import (
    CALIBRATION_SCHEMA_VERSION,
    IDENTITY_AGGREGATION,
    CalibrationArtifact,
    file_sha256,
    write_calibration_artifact,
)
from face_access.camera import parse_camera_source
from face_access.config import load_config


def test_parse_camera_source_converts_only_unsigned_integer_to_index() -> None:
    assert parse_camera_source("0") == 0
    assert parse_camera_source("rtsp://camera/stream") == "rtsp://camera/stream"
    assert parse_camera_source("/dev/video0") == "/dev/video0"


def test_load_config_resolves_paths_relative_to_config_file(tmp_path: Path) -> None:
    config_path = tmp_path / "config.yaml"
    config_path.write_text(
        """
camera:
  source: "0"
uniface:
  cache_dir: third_party/3DDFA_V2
recognition:
  model_path: models/sface.onnx
security:
  master_key_file: secrets/key.b64
database:
  url: sqlite:///data/test.db
""",
        encoding="utf-8",
    )
    config = load_config(config_path)
    assert config.uniface.cache_dir == (tmp_path / "third_party/3DDFA_V2").resolve()
    assert config.recognition.model_path == (tmp_path / "models/sface.onnx").resolve()
    assert config.security.master_key_file == (tmp_path / "secrets/key.b64").resolve()


def test_load_config_rejects_invalid_temporal_settings(tmp_path: Path) -> None:
    path = tmp_path / "bad.yaml"
    path.write_text(
        """
camera: {source: "0"}
uniface: {cache_dir: third_party/3DDFA_V2}
recognition: {model_path: models/sface.onnx, temporal_window: 2, temporal_hits: 3}
security: {master_key_file: secrets/key.b64}
database: {url: sqlite:///data/test.db}
""",
        encoding="utf-8",
    )
    with pytest.raises(ValueError, match="temporal_hits"):
        load_config(path)


def _write_config(path: Path, recognition: str, authorization: str = "{}") -> None:
    path.write_text(
        f"""
camera: {{source: "0"}}
uniface: {{cache_dir: third_party/3DDFA_V2}}
recognition: {recognition}
security: {{master_key_file: secrets/key.b64}}
database: {{url: sqlite:///data/test.db}}
authorization: {authorization}
""",
        encoding="utf-8",
    )


def test_load_config_rejects_cosine_threshold_below_safety_floor(tmp_path: Path) -> None:
    path = tmp_path / "low_threshold.yaml"
    _write_config(path, "{model_path: models/sface.onnx, cosine_threshold: 0.05}")

    with pytest.raises(ValueError, match="cosine_threshold"):
        load_config(path)


def test_load_config_accepts_cosine_threshold_at_safety_floor(tmp_path: Path) -> None:
    path = tmp_path / "floor_threshold.yaml"
    _write_config(path, "{model_path: models/sface.onnx, cosine_threshold: 0.25}")

    assert load_config(path).recognition.cosine_threshold == 0.25


def test_load_config_rejects_direct_door_actuation(tmp_path: Path) -> None:
    path = tmp_path / "uncalibrated_door.yaml"
    _write_config(
        path,
        "{model_path: models/sface.onnx, threshold_calibrated: false}",
        "{door_actuation_enabled: true}",
    )

    with pytest.raises(ValueError, match="direct door actuation"):
        load_config(path)



def test_load_config_rejects_uncalibrated_face_assertion(tmp_path: Path) -> None:
    path = tmp_path / "uncalibrated_assertion.yaml"
    _write_config(
        path,
        "{model_path: models/sface.onnx, threshold_calibrated: false}",
        "{face_assertion_enabled: true}",
    )

    with pytest.raises(ValueError, match="face_assertion_enabled"):
        load_config(path)


def _calibrated_recognition(tmp_path: Path) -> str:
    model_path = tmp_path / "models" / "sface.onnx"
    model_path.parent.mkdir()
    model_path.write_bytes(b"test model")
    artifact = CalibrationArtifact(
        schema_version=CALIBRATION_SCHEMA_VERSION,
        calibration_id="4f22c2f6-d36a-4c38-9bcf-8d06e12a8292",
        created_at="2026-08-04T00:00:00Z",
        model_name="sface",
        model_version="2021dec",
        model_sha256=file_sha256(model_path),
        aggregation=IDENTITY_AGGREGATION,
        cosine_threshold=0.363,
        second_best_margin=0.05,
        target_fpir=0.001,
        observed_fpir=0.0,
        observed_fnir=0.02,
        development_probe_count=2000,
        evaluation_probe_count=2000,
        evaluation_known_probe_count=1000,
        evaluation_unknown_probe_count=1000,
        evaluation_identity_count=100,
        evaluation_session_count=200,
    )
    artifact_path = tmp_path / "calibration.json"
    write_calibration_artifact(artifact_path, artifact)
    return (
        "{model_path: models/sface.onnx, model_name: sface, model_version: 2021dec, "
        "cosine_threshold: 0.363, second_best_margin: 0.05, "
        "threshold_calibrated: true, calibration_file: calibration.json, "
        f"calibration_sha256: {file_sha256(artifact_path)}}}"
    )


def test_load_config_allows_face_assertion_once_threshold_is_calibrated(tmp_path: Path) -> None:
    path = tmp_path / "calibrated_assertion.yaml"
    _write_config(
        path,
        _calibrated_recognition(tmp_path),
        "{face_assertion_enabled: true}",
    )

    config = load_config(path)

    assert config.authorization.face_assertion_enabled is True
    assert config.recognition.calibration_id == "4f22c2f6-d36a-4c38-9bcf-8d06e12a8292"


def test_load_config_rejects_unbound_calibration_flag(tmp_path: Path) -> None:
    path = tmp_path / "unbound.yaml"
    _write_config(
        path,
        "{model_path: models/sface.onnx, threshold_calibrated: true}",
    )

    with pytest.raises(ValueError, match="calibration_file"):
        load_config(path)


def test_load_config_rejects_string_boolean(tmp_path: Path) -> None:
    path = tmp_path / "string_boolean.yaml"
    _write_config(
        path,
        '{model_path: models/sface.onnx, threshold_calibrated: "false"}',
    )

    with pytest.raises(ValueError, match="must be a boolean"):
        load_config(path)
