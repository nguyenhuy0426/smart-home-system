from __future__ import annotations

from dataclasses import dataclass
from enum import Enum


class ChallengeStatus(str, Enum):
    PENDING = "pending"
    PASSED = "passed"
    FAILED = "failed"


@dataclass(frozen=True, slots=True)
class LivenessResult:
    status: ChallengeStatus
    prompt: str
    security_level: str


@dataclass(slots=True)
class _ChallengeState:
    stage: int
    started_at: float


class PoseChallenge:
    """A head-turn challenge; useful against static photos, not a full PAD system."""

    def __init__(self, *, center_abs_yaw: float, turn_yaw: float, timeout_seconds: float) -> None:
        if center_abs_yaw <= 0 or turn_yaw <= center_abs_yaw:
            raise ValueError("turn_yaw must be greater than center_abs_yaw")
        if timeout_seconds <= 0:
            raise ValueError("timeout_seconds must be positive")
        self.center_abs_yaw = center_abs_yaw
        self.turn_yaw = turn_yaw
        self.timeout_seconds = timeout_seconds
        self._states: dict[int, _ChallengeState] = {}

    def observe(self, *, track_id: int, yaw_deg: float, now: float) -> LivenessResult:
        state = self._states.get(track_id)
        if state is None:
            state = _ChallengeState(stage=0, started_at=now)
            self._states[track_id] = state
        if now - state.started_at > self.timeout_seconds:
            self._states.pop(track_id, None)
            return LivenessResult(ChallengeStatus.FAILED, "challenge timed out", "challenge_only")

        if state.stage == 0:
            if abs(yaw_deg) <= self.center_abs_yaw:
                state.stage = 1
            return LivenessResult(ChallengeStatus.PENDING, "look left", "challenge_only")
        if state.stage == 1:
            if yaw_deg <= -self.turn_yaw:
                state.stage = 2
            return LivenessResult(ChallengeStatus.PENDING, "look right", "challenge_only")
        if yaw_deg >= self.turn_yaw:
            self._states.pop(track_id, None)
            return LivenessResult(ChallengeStatus.PASSED, "challenge passed", "challenge_only")
        return LivenessResult(ChallengeStatus.PENDING, "look right", "challenge_only")

    def reset(self, track_id: int) -> None:
        self._states.pop(track_id, None)
