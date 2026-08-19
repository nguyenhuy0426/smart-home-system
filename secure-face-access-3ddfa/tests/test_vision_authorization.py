from __future__ import annotations

from face_access.authorization import AuthorizationPolicy


def test_authorization_fails_closed_for_uncalibrated_threshold_or_weak_liveness() -> None:
    policy = AuthorizationPolicy(
        threshold_calibrated=False,
        face_assertion_enabled=True,
        require_pad_for_assertion=True,
    )
    result = policy.evaluate(matched=True, liveness_status="passed", liveness_security="challenge_only")
    assert result.face_assertion_eligible is False
    assert result.attendance_accepted is False
    assert result.reason == "threshold_not_calibrated"

    policy = AuthorizationPolicy(
        threshold_calibrated=True,
        face_assertion_enabled=True,
        require_pad_for_assertion=True,
    )
    result = policy.evaluate(matched=True, liveness_status="passed", liveness_security="challenge_only")
    assert result.face_assertion_eligible is False
    assert result.attendance_accepted is True
    assert result.reason == "production_pad_required"

    result = policy.evaluate(matched=True, liveness_status="passed", liveness_security="pad")
    assert result.face_assertion_eligible is True
    assert result.attendance_accepted is True
    assert result.reason == "face_assertion_eligible"
