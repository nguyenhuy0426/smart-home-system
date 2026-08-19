from __future__ import annotations

from dataclasses import dataclass


@dataclass(frozen=True, slots=True)
class AuthorizationResult:
    face_assertion_eligible: bool
    attendance_accepted: bool
    reason: str


class AuthorizationPolicy:
    def __init__(
        self,
        *,
        threshold_calibrated: bool,
        face_assertion_enabled: bool,
        require_pad_for_assertion: bool = True,
    ) -> None:
        self.threshold_calibrated = threshold_calibrated
        self.face_assertion_enabled = face_assertion_enabled
        self.require_pad_for_assertion = require_pad_for_assertion

    def evaluate(
        self,
        *,
        matched: bool,
        liveness_status: str,
        liveness_security: str,
    ) -> AuthorizationResult:
        if not matched:
            return AuthorizationResult(False, False, "identity_not_matched")
        if not self.threshold_calibrated:
            return AuthorizationResult(False, False, "threshold_not_calibrated")
        if liveness_status != "passed":
            return AuthorizationResult(False, False, "liveness_not_passed")
        attendance_accepted = True
        if not self.face_assertion_enabled:
            return AuthorizationResult(False, attendance_accepted, "face_assertion_disabled")
        if self.require_pad_for_assertion and liveness_security != "pad":
            return AuthorizationResult(False, attendance_accepted, "production_pad_required")
        return AuthorizationResult(
            True, attendance_accepted, "face_assertion_eligible"
        )
