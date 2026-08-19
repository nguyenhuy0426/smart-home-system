from __future__ import annotations

from datetime import UTC, datetime, timedelta

from face_access.attendance import AttendanceCooldown
from face_access.liveness import ChallengeStatus, PoseChallenge


def test_pose_challenge_requires_center_left_right_sequence() -> None:
    challenge = PoseChallenge(center_abs_yaw=12.0, turn_yaw=25.0, timeout_seconds=10.0)
    now = 100.0

    assert challenge.observe(track_id=1, yaw_deg=0.0, now=now).status is ChallengeStatus.PENDING
    assert challenge.observe(track_id=1, yaw_deg=-30.0, now=now + 1).status is ChallengeStatus.PENDING
    result = challenge.observe(track_id=1, yaw_deg=31.0, now=now + 2)

    assert result.status is ChallengeStatus.PASSED
    assert result.security_level == "challenge_only"


def test_attendance_cooldown_suppresses_duplicate_events() -> None:
    cooldown = AttendanceCooldown(seconds=60)
    t0 = datetime(2026, 7, 30, 10, 0, tzinfo=UTC)

    assert cooldown.should_record("p1", "entry", t0) is True
    assert cooldown.should_record("p1", "entry", t0 + timedelta(seconds=20)) is False
    assert cooldown.should_record("p1", "entry", t0 + timedelta(seconds=61)) is True
