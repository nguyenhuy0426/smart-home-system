from __future__ import annotations

import numpy as np
import pytest

from face_access.domain import TemplateRecord
from face_access.enrollment import (
    EnrollmentSample,
    check_enrollment_identity,
    validate_enrollment_samples,
)


def _unit(values: list[float]) -> np.ndarray:
    vector = np.asarray(values, dtype=np.float32)
    return vector / np.linalg.norm(vector)


def test_enrollment_requires_consistent_identity_and_pose_diversity() -> None:
    base = _unit([1.0, 0.0, 0.0])
    samples = [
        EnrollmentSample(base, -20.0),
        EnrollmentSample(_unit([0.99, 0.02, 0.0]), 0.0),
        EnrollmentSample(_unit([0.98, 0.03, 0.0]), 21.0),
    ]

    embeddings = validate_enrollment_samples(
        samples,
        consistency_threshold=0.8,
        center_abs_yaw=10.0,
        side_yaw=15.0,
        minimum_yaw_span=30.0,
    )

    assert len(embeddings) == 3
    assert all(np.isclose(np.linalg.norm(item), 1.0) for item in embeddings)


def test_enrollment_rejects_mixed_identities() -> None:
    samples = [
        EnrollmentSample(_unit([1.0, 0.0]), -20.0),
        EnrollmentSample(_unit([0.0, 1.0]), 0.0),
        EnrollmentSample(_unit([1.0, 0.0]), 20.0),
    ]

    with pytest.raises(ValueError, match="identity-consistent"):
        validate_enrollment_samples(
            samples,
            consistency_threshold=0.5,
            center_abs_yaw=10.0,
            side_yaw=15.0,
            minimum_yaw_span=30.0,
        )


def test_enrollment_rejects_duplicate_existing_person() -> None:
    templates = [
        TemplateRecord("person-a", "Alice", "a1", _unit([1.0, 0.0])),
        TemplateRecord("person-b", "Bob", "b1", _unit([0.0, 1.0])),
    ]

    decision = check_enrollment_identity(
        [_unit([0.99, 0.01]), _unit([0.98, 0.02])],
        templates,
        target_person_id="new-person",
        threshold=0.5,
        second_best_margin=0.05,
    )

    assert decision.accepted is False
    assert decision.reason == "duplicate_of_existing_identity"
    assert decision.matched_person_id == "person-a"


def test_enrollment_accepts_additional_samples_for_same_person() -> None:
    templates = [
        TemplateRecord("person-a", "Alice", "a1", _unit([1.0, 0.0])),
        TemplateRecord("person-b", "Bob", "b1", _unit([0.0, 1.0])),
    ]

    decision = check_enrollment_identity(
        [_unit([0.99, 0.01]), _unit([0.98, 0.02])],
        templates,
        target_person_id="person-a",
        threshold=0.5,
        second_best_margin=0.05,
    )

    assert decision.accepted is True
    assert decision.reason == "consistent_with_existing_identity"


def test_enrollment_rejects_missing_pose_bucket() -> None:
    samples = [
        EnrollmentSample(_unit([1.0, 0.0]), -5.0),
        EnrollmentSample(_unit([1.0, 0.01]), 0.0),
        EnrollmentSample(_unit([1.0, 0.02]), 20.0),
    ]

    with pytest.raises(ValueError, match="left-pose"):
        validate_enrollment_samples(
            samples,
            consistency_threshold=0.5,
            center_abs_yaw=10.0,
            side_yaw=15.0,
            minimum_yaw_span=20.0,
        )

