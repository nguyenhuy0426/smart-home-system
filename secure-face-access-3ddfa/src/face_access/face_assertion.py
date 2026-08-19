from __future__ import annotations

import base64
from dataclasses import asdict, dataclass
import hashlib
import hmac
import json
import math
import re
import threading
from typing import Mapping
from uuid import UUID

from .calibration import IDENTITY_AGGREGATION


FACE_ASSERTION_VERSION = 1
FACE_ASSERTION_PREFIX = "fa1"
_IDENTIFIER_RE = re.compile(r"^[A-Za-z0-9._:-]{1,128}$")
_CHALLENGE_RE = re.compile(r"^[A-Za-z0-9_-]{22,128}$")
_SHA256_RE = re.compile(r"^[0-9a-f]{64}$")


class FaceAssertionError(ValueError):
    pass


@dataclass(frozen=True, slots=True)
class FaceAssertionClaims:
    version: int
    assertion_id: str
    challenge_id: str
    issuer_id: str
    audience_controller_id: str
    subject_id: str
    camera_id: str
    issued_at_epoch: int
    expires_at_epoch: int
    factor: str
    result: str
    score_ppm: int
    model_name: str
    model_version: str
    model_sha256: str
    aggregation: str
    calibration_id: str
    pad_provider: str
    pad_version: str
    pad_result: str
    key_id: str

    def to_dict(self) -> dict[str, object]:
        return asdict(self)


def _b64url_encode(value: bytes) -> str:
    return base64.urlsafe_b64encode(value).rstrip(b"=").decode("ascii")


def _b64url_decode(value: str, name: str) -> bytes:
    if not value or re.fullmatch(r"[A-Za-z0-9_-]+", value) is None:
        raise FaceAssertionError(f"{name} is not canonical base64url")
    padding = "=" * (-len(value) % 4)
    try:
        decoded = base64.b64decode(
            value + padding,
            altchars=b"-_",
            validate=True,
        )
    except (ValueError, base64.binascii.Error) as exc:
        raise FaceAssertionError(f"{name} is not valid base64url") from exc
    if _b64url_encode(decoded) != value:
        raise FaceAssertionError(f"{name} is not canonical base64url")
    return decoded


def _identifier(value: object, name: str) -> str:
    if not isinstance(value, str) or _IDENTIFIER_RE.fullmatch(value) is None:
        raise FaceAssertionError(f"{name} has an invalid identifier")
    return value


def _integer(value: object, name: str) -> int:
    if isinstance(value, bool) or not isinstance(value, int):
        raise FaceAssertionError(f"{name} must be an integer")
    return value


def _uuid(value: object, name: str) -> str:
    if not isinstance(value, str):
        raise FaceAssertionError(f"{name} must be a UUID")
    try:
        parsed = UUID(value)
    except ValueError as exc:
        raise FaceAssertionError(f"{name} must be a UUID") from exc
    if str(parsed) != value:
        raise FaceAssertionError(f"{name} must use canonical lowercase UUID form")
    return value


def claims_from_dict(raw: object, *, maximum_ttl_seconds: int) -> FaceAssertionClaims:
    if not isinstance(raw, dict):
        raise FaceAssertionError("face assertion payload must be an object")
    expected = set(FaceAssertionClaims.__dataclass_fields__)
    missing = expected - raw.keys()
    extra = raw.keys() - expected
    if missing or extra:
        raise FaceAssertionError(
            f"invalid face assertion keys: missing={sorted(missing)}, extra={sorted(extra)}"
        )
    version = _integer(raw["version"], "version")
    if version != FACE_ASSERTION_VERSION:
        raise FaceAssertionError(f"unsupported face assertion version: {version}")
    challenge_id = raw["challenge_id"]
    if not isinstance(challenge_id, str) or _CHALLENGE_RE.fullmatch(challenge_id) is None:
        raise FaceAssertionError("challenge_id must be 128-bit-or-stronger base64url")
    if len(_b64url_decode(challenge_id, "challenge_id")) < 16:
        raise FaceAssertionError("challenge_id must contain at least 128 random bits")
    issued_at = _integer(raw["issued_at_epoch"], "issued_at_epoch")
    expires_at = _integer(raw["expires_at_epoch"], "expires_at_epoch")
    if issued_at <= 0:
        raise FaceAssertionError("issued_at_epoch must be positive")
    if expires_at <= issued_at or expires_at - issued_at > maximum_ttl_seconds:
        raise FaceAssertionError(
            f"assertion lifetime must be in [1, {maximum_ttl_seconds}] seconds"
        )
    score_ppm = _integer(raw["score_ppm"], "score_ppm")
    if score_ppm < 0 or score_ppm > 1_000_000:
        raise FaceAssertionError("score_ppm must be in [0, 1000000]")
    model_sha256 = raw["model_sha256"]
    if not isinstance(model_sha256, str) or _SHA256_RE.fullmatch(model_sha256) is None:
        raise FaceAssertionError("model_sha256 must be lowercase SHA-256 hex")
    factor = raw["factor"]
    result = raw["result"]
    aggregation = raw["aggregation"]
    pad_result = raw["pad_result"]
    if factor != "face" or result != "accepted":
        raise FaceAssertionError("only accepted face-factor assertions are valid")
    if aggregation != IDENTITY_AGGREGATION:
        raise FaceAssertionError(f"unsupported aggregation: {aggregation}")
    if pad_result != "passed":
        raise FaceAssertionError("a production PAD pass is required")
    return FaceAssertionClaims(
        version=version,
        assertion_id=_uuid(raw["assertion_id"], "assertion_id"),
        challenge_id=challenge_id,
        issuer_id=_identifier(raw["issuer_id"], "issuer_id"),
        audience_controller_id=_identifier(
            raw["audience_controller_id"], "audience_controller_id"
        ),
        subject_id=_identifier(raw["subject_id"], "subject_id"),
        camera_id=_identifier(raw["camera_id"], "camera_id"),
        issued_at_epoch=issued_at,
        expires_at_epoch=expires_at,
        factor=factor,
        result=result,
        score_ppm=score_ppm,
        model_name=_identifier(raw["model_name"], "model_name"),
        model_version=_identifier(raw["model_version"], "model_version"),
        model_sha256=model_sha256,
        aggregation=aggregation,
        calibration_id=_uuid(raw["calibration_id"], "calibration_id"),
        pad_provider=_identifier(raw["pad_provider"], "pad_provider"),
        pad_version=_identifier(raw["pad_version"], "pad_version"),
        pad_result=pad_result,
        key_id=_identifier(raw["key_id"], "key_id"),
    )


def sign_face_assertion(
    claims: FaceAssertionClaims,
    *,
    secret: bytes,
    maximum_ttl_seconds: int = 5,
) -> str:
    if len(secret) < 32:
        raise FaceAssertionError("Face Assertion HMAC secret must be at least 32 bytes")
    validated = claims_from_dict(
        claims.to_dict(), maximum_ttl_seconds=maximum_ttl_seconds
    )
    payload = json.dumps(
        validated.to_dict(),
        separators=(",", ":"),
        sort_keys=True,
        ensure_ascii=True,
    ).encode("ascii")
    payload_segment = _b64url_encode(payload)
    signing_input = f"{FACE_ASSERTION_PREFIX}.{payload_segment}".encode("ascii")
    signature = hmac.new(secret, signing_input, hashlib.sha256).digest()
    return f"{FACE_ASSERTION_PREFIX}.{payload_segment}.{_b64url_encode(signature)}"


class AssertionReplayCache:
    def __init__(self, *, maximum_entries: int = 4096) -> None:
        if maximum_entries <= 0:
            raise ValueError("maximum_entries must be positive")
        self.maximum_entries = maximum_entries
        self._entries: dict[str, int] = {}
        self._lock = threading.Lock()

    def check_and_store(
        self,
        assertion_id: str,
        *,
        expires_at_epoch: int,
        now_epoch: int,
    ) -> None:
        with self._lock:
            self._entries = {
                key: expiry for key, expiry in self._entries.items() if expiry >= now_epoch
            }
            if assertion_id in self._entries:
                raise FaceAssertionError("face assertion replay detected")
            if len(self._entries) >= self.maximum_entries:
                raise FaceAssertionError("face assertion replay cache is full")
            self._entries[assertion_id] = expires_at_epoch


class FaceAssertionVerifier:
    def __init__(
        self,
        *,
        keys: Mapping[str, bytes],
        expected_issuer_id: str,
        expected_controller_id: str,
        allowed_model_sha256s: frozenset[str],
        allowed_calibration_ids: frozenset[str],
        replay_cache: AssertionReplayCache,
        maximum_ttl_seconds: int = 5,
        clock_skew_seconds: int = 2,
    ) -> None:
        if not keys or any(len(secret) < 32 for secret in keys.values()):
            raise ValueError("every Face Assertion HMAC key must be at least 32 bytes")
        if maximum_ttl_seconds <= 0:
            raise ValueError("maximum_ttl_seconds must be positive")
        if clock_skew_seconds < 0:
            raise ValueError("clock_skew_seconds must be non-negative")
        self.keys = dict(keys)
        self.expected_issuer_id = _identifier(expected_issuer_id, "expected_issuer_id")
        self.expected_controller_id = _identifier(
            expected_controller_id, "expected_controller_id"
        )
        if not allowed_model_sha256s or any(
            _SHA256_RE.fullmatch(value) is None for value in allowed_model_sha256s
        ):
            raise ValueError("allowed_model_sha256s must contain lowercase SHA-256 values")
        if not allowed_calibration_ids:
            raise ValueError("allowed_calibration_ids must not be empty")
        for calibration_id in allowed_calibration_ids:
            _uuid(calibration_id, "allowed_calibration_id")

        self.allowed_model_sha256s = frozenset(allowed_model_sha256s)
        self.allowed_calibration_ids = frozenset(allowed_calibration_ids)
        self.replay_cache = replay_cache
        self.maximum_ttl_seconds = maximum_ttl_seconds
        self.clock_skew_seconds = clock_skew_seconds

    def verify(
        self,
        token: str,
        *,
        expected_challenge_id: str,
        now_epoch: int,
    ) -> FaceAssertionClaims:
        if not isinstance(token, str):
            raise FaceAssertionError("face assertion token must be text")
        if len(token) > 8192:
            raise FaceAssertionError("face assertion token exceeds 8192 bytes")
        if len(_b64url_decode(expected_challenge_id, "expected_challenge_id")) < 16:
            raise FaceAssertionError("expected_challenge_id is weaker than 128 bits")
        parts = token.split(".")
        if len(parts) != 3 or parts[0] != FACE_ASSERTION_PREFIX:
            raise FaceAssertionError("unsupported or malformed face assertion envelope")
        payload_bytes = _b64url_decode(parts[1], "payload")
        signature = _b64url_decode(parts[2], "signature")
        if len(signature) != hashlib.sha256().digest_size:
            raise FaceAssertionError("invalid face assertion signature length")
        try:
            raw = json.loads(payload_bytes.decode("ascii"))
        except (UnicodeDecodeError, json.JSONDecodeError) as exc:
            raise FaceAssertionError("face assertion payload is not valid JSON") from exc
        claims = claims_from_dict(
            raw,
            maximum_ttl_seconds=self.maximum_ttl_seconds,
        )
        secret = self.keys.get(claims.key_id)
        if secret is None:
            raise FaceAssertionError("unknown Face Assertion key_id")
        signing_input = f"{FACE_ASSERTION_PREFIX}.{parts[1]}".encode("ascii")
        expected_signature = hmac.new(secret, signing_input, hashlib.sha256).digest()
        if not hmac.compare_digest(signature, expected_signature):
            raise FaceAssertionError("invalid Face Assertion signature")
        if claims.issuer_id != self.expected_issuer_id:
            raise FaceAssertionError("unexpected Face Assertion issuer")
        if claims.audience_controller_id != self.expected_controller_id:
            raise FaceAssertionError("Face Assertion audience mismatch")
        if not hmac.compare_digest(claims.challenge_id, expected_challenge_id):
            raise FaceAssertionError("Face Assertion challenge mismatch")
        if claims.issued_at_epoch > now_epoch + self.clock_skew_seconds:
            raise FaceAssertionError("Face Assertion was issued in the future")
        if now_epoch > claims.expires_at_epoch:
            raise FaceAssertionError("Face Assertion expired")
        if claims.model_sha256 not in self.allowed_model_sha256s:
            raise FaceAssertionError("Face Assertion model is not allowed")
        if claims.calibration_id not in self.allowed_calibration_ids:
            raise FaceAssertionError("Face Assertion calibration is not allowed")
        self.replay_cache.check_and_store(
            claims.assertion_id,
            expires_at_epoch=claims.expires_at_epoch,
            now_epoch=now_epoch,
        )
        return claims


def score_to_ppm(score: float) -> int:
    if not math.isfinite(score) or score < 0.0 or score > 1.0:
        raise FaceAssertionError("accepted face score must be finite and in [0, 1]")
    return int(round(score * 1_000_000))
