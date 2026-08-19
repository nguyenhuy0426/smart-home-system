from __future__ import annotations

import base64
import json
from pathlib import Path

import pytest

from face_access.calibration import IDENTITY_AGGREGATION
from face_access.face_assertion import (
    FACE_ASSERTION_VERSION,
    AssertionReplayCache,
    FaceAssertionClaims,
    FaceAssertionError,
    FaceAssertionVerifier,
    score_to_ppm,
    sign_face_assertion,
)


SECRET = b"face-assertion-controller-key-32b"
MODEL_SHA256 = "a" * 64
CALIBRATION_ID = "4f22c2f6-d36a-4c38-9bcf-8d06e12a8292"
ASSERTION_ID = "dcdb783c-ad67-478c-a8cf-7ae478e7c491"


def _b64url(value: bytes) -> str:
    return base64.urlsafe_b64encode(value).rstrip(b"=").decode("ascii")


def _challenge(seed: int) -> str:
    return _b64url(bytes((seed + index) % 256 for index in range(16)))


def _claims(
    *,
    challenge_id: str | None = None,
    pad_result: str = "passed",
) -> FaceAssertionClaims:
    return FaceAssertionClaims(
        version=FACE_ASSERTION_VERSION,
        assertion_id=ASSERTION_ID,
        challenge_id=challenge_id or _challenge(1),
        issuer_id="face-node-1",
        audience_controller_id="door-controller-1",
        subject_id="person-123",
        camera_id="camera-1",
        issued_at_epoch=1_000,
        expires_at_epoch=1_005,
        factor="face",
        result="accepted",
        score_ppm=score_to_ppm(0.812345),
        model_name="sface",
        model_version="2021dec",
        model_sha256=MODEL_SHA256,
        aggregation=IDENTITY_AGGREGATION,
        calibration_id=CALIBRATION_ID,
        pad_provider="production-pad",
        pad_version="1.0.0",
        pad_result=pad_result,
        key_id="controller-key-2026-01",
    )


def _verifier() -> FaceAssertionVerifier:
    return FaceAssertionVerifier(
        keys={"controller-key-2026-01": SECRET},
        expected_issuer_id="face-node-1",
        expected_controller_id="door-controller-1",
        allowed_model_sha256s=frozenset({MODEL_SHA256}),
        allowed_calibration_ids=frozenset({CALIBRATION_ID}),
        replay_cache=AssertionReplayCache(maximum_entries=8),
    )


def test_face_assertion_round_trip_and_replay_rejection() -> None:
    claims = _claims()
    token = sign_face_assertion(claims, secret=SECRET)
    verifier = _verifier()

    verified = verifier.verify(
        token,
        expected_challenge_id=claims.challenge_id,
        now_epoch=1_002,
    )

    assert verified == claims
    assert token.count(".") == 2
    with pytest.raises(FaceAssertionError, match="replay"):
        verifier.verify(
            token,
            expected_challenge_id=claims.challenge_id,
            now_epoch=1_002,
        )


def test_face_assertion_rejects_payload_tampering() -> None:
    claims = _claims()
    token = sign_face_assertion(claims, secret=SECRET)
    prefix, payload, signature = token.split(".")
    padding = "=" * (-len(payload) % 4)
    raw = json.loads(base64.urlsafe_b64decode(payload + padding).decode("ascii"))
    raw["subject_id"] = "person-999"
    tampered_payload = _b64url(
        json.dumps(raw, separators=(",", ":"), sort_keys=True).encode("ascii")
    )

    with pytest.raises(FaceAssertionError, match="signature"):
        _verifier().verify(
            f"{prefix}.{tampered_payload}.{signature}",
            expected_challenge_id=claims.challenge_id,
            now_epoch=1_002,
        )


def test_face_assertion_rejects_wrong_challenge_and_expiry() -> None:
    claims = _claims()
    token = sign_face_assertion(claims, secret=SECRET)

    with pytest.raises(FaceAssertionError, match="challenge mismatch"):
        _verifier().verify(
            token,
            expected_challenge_id=_challenge(2),
            now_epoch=1_002,
        )
    with pytest.raises(FaceAssertionError, match="expired"):
        _verifier().verify(
            token,
            expected_challenge_id=claims.challenge_id,
            now_epoch=1_006,
        )


def test_face_assertion_rejects_downgrade_and_unknown_key() -> None:
    claims = _claims()
    token = sign_face_assertion(claims, secret=SECRET)

    with pytest.raises(FaceAssertionError, match="unsupported or malformed"):
        _verifier().verify(
            token.replace("fa1.", "fa0.", 1),
            expected_challenge_id=claims.challenge_id,
            now_epoch=1_002,
        )
    unknown_key_claims = FaceAssertionClaims(
        **{**claims.to_dict(), "key_id": "unknown-key"}
    )
    unknown_key_token = sign_face_assertion(unknown_key_claims, secret=SECRET)
    with pytest.raises(FaceAssertionError, match="unknown"):
        _verifier().verify(
            unknown_key_token,
            expected_challenge_id=claims.challenge_id,
            now_epoch=1_002,
        )


def test_face_assertion_requires_production_pad_and_strong_key() -> None:
    with pytest.raises(FaceAssertionError, match="PAD"):
        sign_face_assertion(_claims(pad_result="not_run"), secret=SECRET)
    with pytest.raises(FaceAssertionError, match="at least 32 bytes"):
        sign_face_assertion(_claims(), secret=b"short")


def test_replay_cache_fails_closed_when_capacity_is_exhausted() -> None:
    cache = AssertionReplayCache(maximum_entries=1)
    cache.check_and_store(ASSERTION_ID, expires_at_epoch=1_005, now_epoch=1_000)

    with pytest.raises(FaceAssertionError, match="cache is full"):
        cache.check_and_store(
            "752372ae-5af4-4c34-8f71-5cc9a470969a",
            expires_at_epoch=1_005,
            now_epoch=1_000,
        )


def test_face_assertion_cross_language_golden_vector() -> None:
    fixture_path = (
        Path(__file__).resolve().parents[1]
        / "docs"
        / "face_assertion_v1_test_vector.json"
    )
    fixture = json.loads(fixture_path.read_text(encoding="utf-8"))
    claims = FaceAssertionClaims(**fixture["claims"])
    secret = fixture["secret_ascii"].encode("ascii")

    assert sign_face_assertion(claims, secret=secret) == fixture["token"]
    verifier = FaceAssertionVerifier(
        keys={claims.key_id: secret},
        expected_issuer_id=claims.issuer_id,
        expected_controller_id=claims.audience_controller_id,
        allowed_model_sha256s=frozenset({claims.model_sha256}),
        allowed_calibration_ids=frozenset({claims.calibration_id}),
        replay_cache=AssertionReplayCache(maximum_entries=4),
    )
    assert verifier.verify(
        fixture["token"],
        expected_challenge_id=fixture["expected_challenge_id"],
        now_epoch=fixture["now_epoch"],
    ) == claims
