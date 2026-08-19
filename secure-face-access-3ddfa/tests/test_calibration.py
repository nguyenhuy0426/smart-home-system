from __future__ import annotations

from pathlib import Path

import pytest

from face_access.calibration import (
    IdentityScore,
    calibrate_identity_scores,
    file_sha256,
    load_calibration_artifact,
    write_calibration_artifact,
)


MODEL_SHA256 = "a" * 64


def _probe_rows(
    *,
    split: str,
    probe_id: str,
    session_id: str,
    person_id: str,
    a_score: float,
    b_score: float,
) -> list[IdentityScore]:
    return [
        IdentityScore(split, probe_id, session_id, person_id, "A", a_score),
        IdentityScore(split, probe_id, session_id, person_id, "B", b_score),
    ]


def _scores() -> list[IdentityScore]:
    rows: list[IdentityScore] = []
    rows += _probe_rows(
        split="development",
        probe_id="d-a",
        session_id="dev-a",
        person_id="A",
        a_score=0.90,
        b_score=0.20,
    )
    rows += _probe_rows(
        split="development",
        probe_id="d-b",
        session_id="dev-b",
        person_id="B",
        a_score=0.30,
        b_score=0.85,
    )
    rows += _probe_rows(
        split="development",
        probe_id="d-u1",
        session_id="dev-u1",
        person_id="__unknown__",
        a_score=0.80,
        b_score=0.10,
    )
    rows += _probe_rows(
        split="development",
        probe_id="d-u2",
        session_id="dev-u2",
        person_id="__unknown__",
        a_score=0.20,
        b_score=0.10,
    )
    rows += _probe_rows(
        split="evaluation",
        probe_id="e-a",
        session_id="eval-a",
        person_id="A",
        a_score=0.88,
        b_score=0.22,
    )
    rows += _probe_rows(
        split="evaluation",
        probe_id="e-b",
        session_id="eval-b",
        person_id="B",
        a_score=0.25,
        b_score=0.82,
    )
    rows += _probe_rows(
        split="evaluation",
        probe_id="e-u1",
        session_id="eval-u1",
        person_id="__unknown__",
        a_score=0.70,
        b_score=0.20,
    )
    rows += _probe_rows(
        split="evaluation",
        probe_id="e-u2",
        session_id="eval-u2",
        person_id="__unknown__",
        a_score=0.20,
        b_score=0.10,
    )
    return rows


def test_calibration_uses_disjoint_evaluation_and_round_trips(tmp_path: Path) -> None:
    artifact = calibrate_identity_scores(
        _scores(),
        model_name="sface",
        model_version="2021dec",
        model_sha256=MODEL_SHA256,
        target_fpir=0.5,
        minimum_threshold=0.25,
    )
    path = tmp_path / "calibration.json"
    write_calibration_artifact(path, artifact)

    assert load_calibration_artifact(path) == artifact
