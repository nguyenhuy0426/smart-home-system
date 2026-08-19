from __future__ import annotations

import csv
from dataclasses import asdict, dataclass
from datetime import UTC, datetime
import hashlib
import json
import math
from pathlib import Path
import re
from typing import Any, Iterable
from uuid import UUID, uuid4


CALIBRATION_SCHEMA_VERSION = 1
IDENTITY_AGGREGATION = "max_template_per_identity"
UNKNOWN_PERSON_ID = "__unknown__"
_SHA256_RE = re.compile(r"^[0-9a-f]{64}$")


@dataclass(frozen=True, slots=True)
class CalibrationArtifact:
    schema_version: int
    calibration_id: str
    created_at: str
    model_name: str
    model_version: str
    model_sha256: str
    aggregation: str
    cosine_threshold: float
    second_best_margin: float
    target_fpir: float
    observed_fpir: float
    observed_fnir: float
    development_probe_count: int
    evaluation_probe_count: int
    evaluation_known_probe_count: int
    evaluation_unknown_probe_count: int
    evaluation_identity_count: int
    evaluation_session_count: int

    def to_dict(self) -> dict[str, object]:
        return asdict(self)


@dataclass(frozen=True, slots=True)
class IdentityScore:
    split: str
    probe_id: str
    probe_session_id: str
    probe_person_id: str
    candidate_person_id: str
    score: float


@dataclass(frozen=True, slots=True)
class _Probe:
    split: str
    probe_id: str
    session_id: str
    person_id: str
    best_person_id: str
    best_score: float
    second_best_score: float

    @property
    def margin(self) -> float:
        return self.best_score - self.second_best_score

    @property
    def is_unknown(self) -> bool:
        return self.person_id == UNKNOWN_PERSON_ID


def file_sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as stream:
        for chunk in iter(lambda: stream.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def _require_exact_keys(raw: dict[str, Any], expected: set[str]) -> None:
    missing = expected - raw.keys()
    extra = raw.keys() - expected
    if missing or extra:
        raise ValueError(
            "invalid calibration artifact keys: "
            f"missing={sorted(missing)}, extra={sorted(extra)}"
        )


def _require_int(value: object, name: str, *, minimum: int = 0) -> int:
    if isinstance(value, bool) or not isinstance(value, int) or value < minimum:
        raise ValueError(f"{name} must be an integer >= {minimum}")
    return value


def _require_float(
    value: object,
    name: str,
    *,
    minimum: float,
    maximum: float,
    maximum_inclusive: bool = True,
) -> float:
    if isinstance(value, bool) or not isinstance(value, (int, float)):
        raise ValueError(f"{name} must be numeric")
    result = float(value)
    upper_ok = result <= maximum if maximum_inclusive else result < maximum
    if not math.isfinite(result) or result < minimum or not upper_ok:
        bracket = "]" if maximum_inclusive else ")"
        raise ValueError(f"{name} must be in [{minimum}, {maximum}{bracket}")
    return result


def calibration_from_dict(raw: object) -> CalibrationArtifact:
    if not isinstance(raw, dict):
        raise ValueError("calibration artifact root must be an object")
    expected = set(CalibrationArtifact.__dataclass_fields__)
    _require_exact_keys(raw, expected)
    schema_version = _require_int(raw["schema_version"], "schema_version", minimum=1)
    if schema_version != CALIBRATION_SCHEMA_VERSION:
        raise ValueError(f"unsupported calibration schema_version: {schema_version}")
    calibration_id = str(raw["calibration_id"])
    try:
        UUID(calibration_id)
    except (ValueError, AttributeError) as exc:
        raise ValueError("calibration_id must be a UUID") from exc
    created_at = str(raw["created_at"])
    try:
        parsed_at = datetime.fromisoformat(created_at.replace("Z", "+00:00"))
    except ValueError as exc:
        raise ValueError("created_at must be an ISO-8601 timestamp") from exc
    if parsed_at.tzinfo is None:
        raise ValueError("created_at must include a timezone")
    model_name = str(raw["model_name"]).strip()
    model_version = str(raw["model_version"]).strip()
    if not model_name or not model_version:
        raise ValueError("model_name and model_version are required")
    model_sha256 = str(raw["model_sha256"])
    if _SHA256_RE.fullmatch(model_sha256) is None:
        raise ValueError("model_sha256 must be 64 lowercase hexadecimal characters")
    aggregation = str(raw["aggregation"])
    if aggregation != IDENTITY_AGGREGATION:
        raise ValueError(f"unsupported aggregation: {aggregation}")
    return CalibrationArtifact(
        schema_version=schema_version,
        calibration_id=calibration_id,
        created_at=created_at,
        model_name=model_name,
        model_version=model_version,
        model_sha256=model_sha256,
        aggregation=aggregation,
        cosine_threshold=_require_float(
            raw["cosine_threshold"], "cosine_threshold", minimum=-1.0, maximum=1.0
        ),
        second_best_margin=_require_float(
            raw["second_best_margin"], "second_best_margin", minimum=0.0, maximum=2.0
        ),
        target_fpir=_require_float(
            raw["target_fpir"],
            "target_fpir",
            minimum=0.0,
            maximum=1.0,
            maximum_inclusive=False,
        ),
        observed_fpir=_require_float(
            raw["observed_fpir"], "observed_fpir", minimum=0.0, maximum=1.0
        ),
        observed_fnir=_require_float(
            raw["observed_fnir"], "observed_fnir", minimum=0.0, maximum=1.0
        ),
        development_probe_count=_require_int(
            raw["development_probe_count"], "development_probe_count", minimum=1
        ),
        evaluation_probe_count=_require_int(
            raw["evaluation_probe_count"], "evaluation_probe_count", minimum=1
        ),
        evaluation_known_probe_count=_require_int(
            raw["evaluation_known_probe_count"], "evaluation_known_probe_count", minimum=1
        ),
        evaluation_unknown_probe_count=_require_int(
            raw["evaluation_unknown_probe_count"], "evaluation_unknown_probe_count", minimum=1
        ),
        evaluation_identity_count=_require_int(
            raw["evaluation_identity_count"], "evaluation_identity_count", minimum=1
        ),
        evaluation_session_count=_require_int(
            raw["evaluation_session_count"], "evaluation_session_count", minimum=1
        ),
    )


def load_calibration_artifact(path: Path) -> CalibrationArtifact:
    try:
        raw = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, json.JSONDecodeError) as exc:
        raise ValueError(f"cannot load calibration artifact {path}: {exc}") from exc
    return calibration_from_dict(raw)


def write_calibration_artifact(path: Path, artifact: CalibrationArtifact) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    serialized = json.dumps(artifact.to_dict(), indent=2, sort_keys=True) + "\n"
    path.write_text(serialized, encoding="utf-8")


def read_identity_scores(path: Path) -> list[IdentityScore]:
    required = {
        "split",
        "probe_id",
        "probe_session_id",
        "probe_person_id",
        "candidate_person_id",
        "score",
    }
    output: list[IdentityScore] = []
    with path.open("r", encoding="utf-8", newline="") as stream:
        reader = csv.DictReader(stream)
        if reader.fieldnames is None or set(reader.fieldnames) != required:
            raise ValueError(f"score CSV columns must be exactly {sorted(required)}")
        for line_number, row in enumerate(reader, start=2):
            split = row["split"].strip()
            if split not in {"development", "evaluation"}:
                raise ValueError(f"line {line_number}: split must be development or evaluation")
            values = {
                name: row[name].strip()
                for name in required - {"score", "split"}
            }
            if not all(values.values()):
                raise ValueError(f"line {line_number}: identifiers must be non-empty")
            try:
                score = float(row["score"])
            except ValueError as exc:
                raise ValueError(f"line {line_number}: score must be numeric") from exc
            if not math.isfinite(score) or score < -1.0 or score > 1.0:
                raise ValueError(f"line {line_number}: score must be finite and in [-1, 1]")
            output.append(IdentityScore(split=split, score=score, **values))
    if not output:
        raise ValueError("score CSV is empty")
    return output


def _aggregate_probes(rows: Iterable[IdentityScore]) -> list[_Probe]:
    grouped: dict[tuple[str, str], list[IdentityScore]] = {}
    for row in rows:
        grouped.setdefault((row.split, row.probe_id), []).append(row)
    probes: list[_Probe] = []
    for (split, probe_id), candidates in grouped.items():
        sessions = {row.probe_session_id for row in candidates}
        people = {row.probe_person_id for row in candidates}
        candidate_ids = [row.candidate_person_id for row in candidates]
        if len(sessions) != 1 or len(people) != 1:
            raise ValueError(f"probe {probe_id!r} has inconsistent metadata")
        if len(candidate_ids) != len(set(candidate_ids)):
            raise ValueError(f"probe {probe_id!r} repeats a candidate identity")
        person_id = next(iter(people))
        if person_id != UNKNOWN_PERSON_ID and person_id not in candidate_ids:
            raise ValueError(f"known probe {probe_id!r} has no genuine candidate")
        ranked = sorted(candidates, key=lambda row: (-row.score, row.candidate_person_id))
        probes.append(
            _Probe(
                split=split,
                probe_id=probe_id,
                session_id=next(iter(sessions)),
                person_id=person_id,
                best_person_id=ranked[0].candidate_person_id,
                best_score=ranked[0].score,
                second_best_score=ranked[1].score if len(ranked) > 1 else -1.0,
            )
        )
    development_sessions = {p.session_id for p in probes if p.split == "development"}
    evaluation_sessions = {p.session_id for p in probes if p.split == "evaluation"}
    overlap = development_sessions & evaluation_sessions
    if overlap:
        raise ValueError(f"development/evaluation sessions overlap: {sorted(overlap)}")
    return probes


def _metrics(
    probes: list[_Probe], threshold: float, margin: float
) -> tuple[float, float]:
    unknown = [probe for probe in probes if probe.is_unknown]
    known = [probe for probe in probes if not probe.is_unknown]
    if not unknown or not known:
        raise ValueError("each split requires known and unknown probes")
    false_accepts = sum(
        probe.best_score >= threshold and probe.margin >= margin for probe in unknown
    )
    correct_accepts = sum(
        probe.best_person_id == probe.person_id
        and probe.best_score >= threshold
        and probe.margin >= margin
        for probe in known
    )
    return false_accepts / len(unknown), 1.0 - (correct_accepts / len(known))


def _select_operating_point(
    probes: list[_Probe], *, target_fpir: float, minimum_threshold: float
) -> tuple[float, float]:
    unknown = [probe for probe in probes if probe.is_unknown]
    minimum_unknown = math.ceil(1.0 / target_fpir)
    if len(unknown) < minimum_unknown:
        raise ValueError(
            f"development split needs at least {minimum_unknown} unknown probes "
            f"for target_fpir={target_fpir}"
        )
    allowed_false_accepts = math.floor(target_fpir * len(unknown))
    raw_thresholds = {minimum_threshold, 1.0}
    for probe in probes:
        if probe.best_score >= minimum_threshold:
            raw_thresholds.add(probe.best_score)
            raw_thresholds.add(min(math.nextafter(probe.best_score, math.inf), 1.0))
    candidates: list[tuple[float, float, float]] = []
    for threshold in sorted(raw_thresholds):
        accepted_unknown_margins = sorted(
            (probe.margin for probe in unknown if probe.best_score >= threshold),
            reverse=True,
        )
        if len(accepted_unknown_margins) <= allowed_false_accepts:
            margin = 0.0
        else:
            margin = math.nextafter(
                accepted_unknown_margins[allowed_false_accepts], math.inf
            )
        if margin > 2.0:
            continue
        fpir, fnir = _metrics(probes, threshold, margin)
        if fpir <= target_fpir:
            candidates.append((fnir, threshold, margin))
    if not candidates:
        raise ValueError("no operating point satisfies target_fpir")
    _, threshold, margin = min(candidates)
    return threshold, margin


def calibrate_identity_scores(
    rows: Iterable[IdentityScore],
    *,
    model_name: str,
    model_version: str,
    model_sha256: str,
    target_fpir: float,
    minimum_threshold: float,
) -> CalibrationArtifact:
    if _SHA256_RE.fullmatch(model_sha256) is None:
        raise ValueError("model_sha256 must be 64 lowercase hexadecimal characters")
    target_fpir = _require_float(
        target_fpir,
        "target_fpir",
        minimum=0.0,
        maximum=1.0,
        maximum_inclusive=False,
    )
    probes = _aggregate_probes(rows)
    development = [probe for probe in probes if probe.split == "development"]
    evaluation = [probe for probe in probes if probe.split == "evaluation"]
    if not development or not evaluation:
        raise ValueError("both development and evaluation splits are required")
    evaluation_unknown = [probe for probe in evaluation if probe.is_unknown]
    minimum_unknown = math.ceil(1.0 / target_fpir)
    if len(evaluation_unknown) < minimum_unknown:
        raise ValueError(
            f"evaluation split needs at least {minimum_unknown} unknown probes "
            f"for target_fpir={target_fpir}"
        )
    threshold, margin = _select_operating_point(
        development,
        target_fpir=target_fpir,
        minimum_threshold=minimum_threshold,
    )
    observed_fpir, observed_fnir = _metrics(evaluation, threshold, margin)
    evaluation_known = [probe for probe in evaluation if not probe.is_unknown]
    identities = {
        probe.person_id for probe in evaluation_known
    } | {probe.best_person_id for probe in evaluation}
    return CalibrationArtifact(
        schema_version=CALIBRATION_SCHEMA_VERSION,
        calibration_id=str(uuid4()),
        created_at=datetime.now(UTC).isoformat().replace("+00:00", "Z"),
        model_name=model_name,
        model_version=model_version,
        model_sha256=model_sha256,
        aggregation=IDENTITY_AGGREGATION,
        cosine_threshold=threshold,
        second_best_margin=margin,
        target_fpir=target_fpir,
        observed_fpir=observed_fpir,
        observed_fnir=observed_fnir,
        development_probe_count=len(development),
        evaluation_probe_count=len(evaluation),
        evaluation_known_probe_count=len(evaluation_known),
        evaluation_unknown_probe_count=len(evaluation_unknown),
        evaluation_identity_count=len(identities),
        evaluation_session_count=len({probe.session_id for probe in evaluation}),
    )

