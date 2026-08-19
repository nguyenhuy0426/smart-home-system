from __future__ import annotations

from pathlib import Path

import numpy as np

from face_access.config import (
    AppConfig,
    AuthorizationConfig,
    CameraConfig,
    DatabaseConfig,
    RecognitionConfig,
    SecurityConfig,
    UniFaceConfig,
)
from face_access.domain import BoundingBox, TemplateRecord
from face_access.passive_liveness import PassiveLivenessResult
from face_access.pipeline import RecognitionPipeline
from face_access.uniface_vision import FaceGeometry


class _Repository:
    def __init__(self, templates: list[TemplateRecord]) -> None:
        self.templates = templates
        self.events: list[dict[str, object]] = []

    def list_active_templates(
        self, *, model_name: str, model_version: str
    ) -> list[TemplateRecord]:
        assert model_name == "arcface"
        assert model_version == "test"
        return self.templates

    def record_event(self, **event: object) -> str:
        self.events.append(event)
        return "event-1"


class _Analyzer:
    def __init__(self, yaws: list[float]) -> None:
        self.yaws = iter(yaws)

    def analyze(self, frame: np.ndarray) -> list[FaceGeometry]:
        return [
            FaceGeometry(
                box=BoundingBox(0.0, 0.0, 64.0, 64.0),
                landmarks=np.zeros((5, 2), dtype=np.float32),
                yaw_deg=next(self.yaws),
                pitch_deg=0.0,
                roll_deg=0.0,
            )
        ]


class _Recognizer:
    def __init__(self, embeddings: list[np.ndarray]) -> None:
        self.embeddings = iter(embeddings)

    def extract(
        self,
        frame: np.ndarray,
        box: BoundingBox,
        landmarks: np.ndarray,
    ) -> np.ndarray:
        return next(self.embeddings)


class _PadDetector:
    def predict(self, frame: np.ndarray, box: BoundingBox) -> PassiveLivenessResult:
        return PassiveLivenessResult(is_real=True, p_real=1.0)


def _config(tmp_path: Path) -> AppConfig:
    return AppConfig(
        camera=CameraConfig(source="0", camera_id="test-camera"),
        uniface=UniFaceConfig(cache_dir=tmp_path),
        recognition=RecognitionConfig(
            model_path=tmp_path / "arcface_mnet.onnx",
            model_version="test",
            cosine_threshold=0.7,
            second_best_margin=0.1,
            threshold_calibrated=True,
            calibration_id="test-calibration",
            temporal_window=3,
            temporal_hits=2,
            min_face_size=20,
            blur_variance_threshold=0.02,
            min_face_brightness=45.0,
            max_face_brightness=210.0,
            min_face_contrast=20.0,
        ),
        security=SecurityConfig(master_key_file=tmp_path / "key"),
        database=DatabaseConfig(url="sqlite://"),
        authorization=AuthorizationConfig(
            attendance_cooldown_seconds=60,
            face_assertion_enabled=False,
            require_pad_for_assertion=True,
        ),
        project_root=tmp_path,
    )


def test_pipeline_does_not_splice_pose_challenge_across_identities(
    tmp_path: Path,
) -> None:
    a = np.array([1.0, 0.0], dtype=np.float32)
    b = np.array([0.0, 1.0], dtype=np.float32)
    repository = _Repository(
        [
            TemplateRecord("person-a", "Alice", "a1", a),
            TemplateRecord("person-b", "Bob", "b1", b),
        ]
    )
    pipeline = RecognitionPipeline(
        config=_config(tmp_path),
        repository=repository,  # type: ignore[arg-type]
        analyzer=_Analyzer([0.0, -30.0, 30.0, 0.0, -30.0, 30.0]),  # type: ignore[arg-type]
        recognizer=_Recognizer([a, b, b, b, b, b]),  # type: ignore[arg-type]
        pad_detector=_PadDetector(),  # type: ignore[arg-type]
    )
    checker = np.indices((64, 64)).sum(axis=0) % 2
    gray = np.where(checker == 0, 60, 190).astype(np.uint8)
    frame = np.repeat(gray[:, :, None], 3, axis=2)

    pipeline.process(frame)
    pipeline.process(frame)
    third = pipeline.process(frame)

    assert repository.events == []
    assert third[0].reason == "liveness_not_passed"

    pipeline.process(frame)
    pipeline.process(frame)
    sixth = pipeline.process(frame)

    assert len(repository.events) == 1
    assert repository.events[0]["person_id"] == "person-b"
