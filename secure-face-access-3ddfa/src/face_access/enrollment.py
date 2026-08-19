from __future__ import annotations

from dataclasses import dataclass
import math
from typing import Sequence

import numpy as np

from .domain import TemplateRecord
from .matching import normalize_embedding


@dataclass(frozen=True, slots=True)
class EnrollmentSample:
    embedding: np.ndarray
    yaw_deg: float


@dataclass(frozen=True, slots=True)
class EnrollmentIdentityDecision:
    accepted: bool
    reason: str
    matched_person_id: str | None
    score: float


def validate_enrollment_samples(
    samples: Sequence[EnrollmentSample],
    *,
    consistency_threshold: float,
    center_abs_yaw: float,
    side_yaw: float,
    minimum_yaw_span: float,
) -> list[np.ndarray]:
    if len(samples) < 3:
        raise ValueError("enrollment requires at least three samples")
    if not 0.0 <= consistency_threshold <= 1.0:
        raise ValueError("consistency_threshold must be in [0, 1]")
    if not 0.0 <= center_abs_yaw < side_yaw:
        raise ValueError("enrollment center_abs_yaw must be smaller than side_yaw")
    if minimum_yaw_span <= 0.0:
        raise ValueError("enrollment minimum_yaw_span must be positive")
    embeddings = [normalize_embedding(sample.embedding) for sample in samples]
    yaws = [float(sample.yaw_deg) for sample in samples]
    if not all(math.isfinite(yaw) for yaw in yaws):
        raise ValueError("enrollment yaw values must be finite")
    matrix = np.stack(embeddings)
    similarities = matrix @ matrix.T
    off_diagonal = similarities[~np.eye(len(embeddings), dtype=bool)]
    if float(np.min(off_diagonal)) < consistency_threshold:
        raise ValueError("enrollment samples are not identity-consistent")
    if not any(abs(yaw) <= center_abs_yaw for yaw in yaws):
        raise ValueError("enrollment requires a frontal sample")
    if not any(yaw <= -side_yaw for yaw in yaws):
        raise ValueError("enrollment requires a left-pose sample")
    if not any(yaw >= side_yaw for yaw in yaws):
        raise ValueError("enrollment requires a right-pose sample")
    if max(yaws) - min(yaws) < minimum_yaw_span:
        raise ValueError("enrollment yaw diversity is insufficient")
    return embeddings


def check_enrollment_identity(
    embeddings: Sequence[np.ndarray],
    templates: Sequence[TemplateRecord],
    *,
    target_person_id: str,
    threshold: float,
    second_best_margin: float,
) -> EnrollmentIdentityDecision:
    if not embeddings:
        raise ValueError("at least one embedding is required")
    if not templates:
        return EnrollmentIdentityDecision(True, "new_gallery_identity", None, -1.0)
    normalized = [normalize_embedding(embedding) for embedding in embeddings]
    per_identity: dict[str, list[float]] = {}
    for query in normalized:
        best_for_probe: dict[str, float] = {}
        for template in templates:
            template_embedding = normalize_embedding(template.embedding)
            if template_embedding.shape != query.shape:
                continue
            score = float(np.dot(query, template_embedding))
            previous = best_for_probe.get(template.person_id)
            if previous is None or score > previous:
                best_for_probe[template.person_id] = score
        for person_id, score in best_for_probe.items():
            per_identity.setdefault(person_id, []).append(score)
    ranked = sorted(
        (
            (float(np.mean(scores)), person_id)
            for person_id, scores in per_identity.items()
            if len(scores) == len(normalized)
        ),
        key=lambda item: (-item[0], item[1]),
    )
    if not ranked:
        return EnrollmentIdentityDecision(True, "new_gallery_identity", None, -1.0)
    best_score, best_person_id = ranked[0]
    scores_by_person = {person_id: score for score, person_id in ranked}
    target_score = scores_by_person.get(target_person_id)
    if target_score is None:
        if best_score >= threshold:
            return EnrollmentIdentityDecision(
                False, "duplicate_of_existing_identity", best_person_id, best_score
            )
        return EnrollmentIdentityDecision(True, "new_gallery_identity", None, best_score)
    if target_score < threshold:
        return EnrollmentIdentityDecision(
            False, "inconsistent_with_existing_identity", target_person_id, target_score
        )
    competing = [(score, person_id) for score, person_id in ranked if person_id != target_person_id]
    if competing:
        competitor_score, competitor_id = competing[0]
        if competitor_score >= threshold and target_score - competitor_score < second_best_margin:
            return EnrollmentIdentityDecision(
                False, "ambiguous_existing_identity", competitor_id, competitor_score
            )
    if best_person_id != target_person_id and best_score >= threshold:
        return EnrollmentIdentityDecision(
            False, "duplicate_of_existing_identity", best_person_id, best_score
        )
    return EnrollmentIdentityDecision(
        True, "consistent_with_existing_identity", target_person_id, target_score
    )

