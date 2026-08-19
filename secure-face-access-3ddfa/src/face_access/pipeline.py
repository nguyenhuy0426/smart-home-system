from __future__ import annotations

import time
from dataclasses import dataclass
from datetime import UTC, datetime
from typing import Sequence

import cv2
import numpy as np

from .attendance import AttendanceCooldown
from .authorization import AuthorizationPolicy
from .config import AppConfig
from .domain import MatchObservation, TemplateRecord
from .liveness import ChallengeStatus, PoseChallenge
from .matching import Matcher
from .passive_liveness import PassiveLivenessDetector
from .quality import QualityGate
from .repository import FaceRepository
from .tracking import IoUTracker, TemporalConsensus
from .uniface_recognition import UniFaceRecognizer
from .uniface_vision import FaceGeometry, UniFaceDetector


@dataclass(frozen=True, slots=True)
class FaceDecision:
    track_id: int
    box: tuple[int, int, int, int]
    label: str
    matched: bool
    score: float
    reason: str


class RecognitionPipeline:
    def __init__(
        self,
        *,
        config: AppConfig,
        repository: FaceRepository,
        analyzer: UniFaceDetector,
        recognizer: UniFaceRecognizer,
        pad_detector: PassiveLivenessDetector,
    ) -> None:
        rc = config.recognition
        self.config = config
        self.repository = repository
        self.analyzer = analyzer
        self.recognizer = recognizer
        self.pad_detector = pad_detector
        self.matcher = Matcher(
            cosine_threshold=rc.cosine_threshold,
            second_best_margin=rc.second_best_margin,
        )
        self.tracker = IoUTracker(iou_threshold=0.3, max_missed_frames=5)
        self.consensus = TemporalConsensus(
            window_size=rc.temporal_window,
            required_hits=rc.temporal_hits,
        )
        self.challenge = PoseChallenge(center_abs_yaw=12.0, turn_yaw=25.0, timeout_seconds=8.0)
        self.quality = QualityGate(
            min_face_size=rc.min_face_size,
            max_abs_yaw=rc.max_abs_yaw,
            max_abs_pitch=rc.max_abs_pitch,
            max_abs_roll=rc.max_abs_roll,
            blur_variance_threshold=rc.blur_variance_threshold,
            min_face_brightness=rc.min_face_brightness,
            max_face_brightness=rc.max_face_brightness,
            min_face_contrast=rc.min_face_contrast,
        )
        self.policy = AuthorizationPolicy(
            threshold_calibrated=rc.threshold_calibrated,
            face_assertion_enabled=config.authorization.face_assertion_enabled,
            require_pad_for_assertion=config.authorization.require_pad_for_assertion,
        )
        self.cooldown = AttendanceCooldown(seconds=config.authorization.attendance_cooldown_seconds)
        self._templates: list[TemplateRecord] = []
        self._last_template_refresh = 0.0
        self._track_identities: dict[int, str] = {}

    def refresh_templates(self, *, force: bool = False) -> None:
        now = time.monotonic()
        if force or now - self._last_template_refresh >= 5.0:
            self._templates = self.repository.list_active_templates(
                model_name=self.config.recognition.model_name,
                model_version=self.config.recognition.model_version,
            )
            self._last_template_refresh = now

    def _reset_track_state(self, track_id: int) -> None:
        self._track_identities.pop(track_id, None)
        self.consensus.clear(track_id)
        self.challenge.reset(track_id)

    def process(self, frame_bgr: np.ndarray) -> list[FaceDecision]:
        self.refresh_templates()
        geometries = self.analyzer.analyze(frame_bgr)
        tracked = self.tracker.update([item.box for item in geometries])
        active_track_ids = {item.track_id for item in tracked}
        for stale_track_id in set(self._track_identities) - active_track_ids:
            self._reset_track_state(stale_track_id)
        decisions: list[FaceDecision] = []
        for tracked_face, geometry in zip(tracked, geometries):
            track_id = tracked_face.track_id
            box = geometry.box
            xyxy = (int(box.x), int(box.y), int(box.x2), int(box.y2))
            quality = self.quality.evaluate(frame_bgr, geometry)
            if not quality.passed:
                self._reset_track_state(track_id)
                decisions.append(
                    FaceDecision(track_id, xyxy, quality.reason, False, -1.0, quality.reason)
                )
                continue
            try:
                embedding = self.recognizer.extract(frame_bgr, box, geometry.landmarks)
            except (ValueError, RuntimeError, cv2.error) as exc:
                self._reset_track_state(track_id)
                decisions.append(
                    FaceDecision(
                        track_id,
                        xyxy,
                        "embedding_failed",
                        False,
                        -1.0,
                        type(exc).__name__,
                    )
                )
                continue
            match = self.matcher.match(embedding, self._templates)
            if not match.matched or match.person_id is None:
                self._reset_track_state(track_id)
                decisions.append(
                    FaceDecision(
                        track_id=track_id,
                        box=xyxy,
                        label=match.reason,
                        matched=False,
                        score=match.best_score,
                        reason=match.reason,
                    )
                )
                continue
            previous_identity = self._track_identities.get(track_id)
            if previous_identity != match.person_id:
                self.consensus.clear(track_id)
                self.challenge.reset(track_id)
                self._track_identities[track_id] = match.person_id
            liveness = self.challenge.observe(
                track_id=track_id,
                yaw_deg=geometry.yaw_deg,
                now=time.monotonic(),
            )
            liveness_security = liveness.security_level
            if liveness.status is ChallengeStatus.PASSED:
                try:
                    pad_result = self.pad_detector.predict(frame_bgr, box)
                except (ValueError, RuntimeError) as exc:
                    self._reset_track_state(track_id)
                    decisions.append(
                        FaceDecision(
                            track_id, xyxy, "pad_check_failed", False, -1.0, type(exc).__name__
                        )
                    )
                    continue
                if pad_result.is_real:
                    liveness_security = "pad"
            consensus = self.consensus.add(
                track_id,
                MatchObservation(match.person_id, match.best_score, match.matched),
            )
            label = match.display_name or match.reason
            if liveness.status is not ChallengeStatus.PASSED:
                label = f"{label} | {liveness.prompt}"
            decision_reason = match.reason
            if consensus is not None and consensus.person_id == match.person_id:
                auth = self.policy.evaluate(
                    matched=match.matched,
                    liveness_status=liveness.status.value,
                    liveness_security=liveness_security,
                )
                decision_reason = auth.reason
                if auth.attendance_accepted:
                    occurred_at = datetime.now(UTC)
                    if self.cooldown.should_record(consensus.person_id, "entry", occurred_at):
                        self.repository.record_event(
                            person_id=consensus.person_id,
                            camera_id=self.config.camera.camera_id,
                            event_type="entry",
                            decision="attendance_accepted",
                            score=consensus.mean_score,
                            liveness=liveness_security,
                            reason=auth.reason,
                            occurred_at=occurred_at,
                        )
                if auth.face_assertion_eligible:
                    label = f"{label} | FACE FACTOR ELIGIBLE"
            if liveness.status is ChallengeStatus.FAILED:
                self._reset_track_state(track_id)
            decisions.append(
                FaceDecision(
                    track_id=track_id,
                    box=xyxy,
                    label=label,
                    matched=match.matched,
                    score=match.best_score,
                    reason=decision_reason,
                )
            )
        return decisions


def draw_decisions(frame_bgr: np.ndarray, decisions: Sequence[FaceDecision]) -> np.ndarray:
    output = frame_bgr.copy()
    for decision in decisions:
        x1, y1, x2, y2 = decision.box
        cv2.rectangle(output, (x1, y1), (x2, y2), (0, 255, 0) if decision.matched else (0, 0, 255), 2)
        score = "" if decision.score < -0.5 else f" {decision.score:.3f}"
        cv2.putText(
            output,
            f"#{decision.track_id} {decision.label}{score}",
            (x1, max(20, y1 - 8)),
            cv2.FONT_HERSHEY_SIMPLEX,
            0.5,
            (255, 255, 255),
            1,
            cv2.LINE_AA,
        )
    return output
