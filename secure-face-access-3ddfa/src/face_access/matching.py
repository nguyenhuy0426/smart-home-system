from __future__ import annotations

from collections.abc import Sequence

import numpy as np

from .domain import MatchResult, TemplateRecord


def normalize_embedding(embedding: np.ndarray) -> np.ndarray:
    vector = np.asarray(embedding, dtype=np.float32).reshape(-1)
    if vector.size == 0:
        raise ValueError("embedding must not be empty")
    if not np.all(np.isfinite(vector)):
        raise ValueError("embedding must contain only finite values")
    norm = float(np.linalg.norm(vector))
    if norm <= 1e-12:
        raise ValueError("embedding must be non-zero")
    return vector / norm


def rank_identity_matches(
    query: np.ndarray,
    templates: Sequence[TemplateRecord],
) -> list[tuple[float, TemplateRecord]]:
    """Return one maximum-cosine score per distinct person."""
    normalized_query = normalize_embedding(query)
    best_by_person: dict[str, tuple[float, TemplateRecord]] = {}
    for template in templates:
        vector = normalize_embedding(template.embedding)
        if vector.shape != normalized_query.shape:
            continue
        score = float(np.dot(normalized_query, vector))
        current = best_by_person.get(template.person_id)
        if current is None or score > current[0]:
            best_by_person[template.person_id] = (score, template)
    return sorted(
        best_by_person.values(),
        key=lambda item: (-item[0], item[1].person_id),
    )


class Matcher:
    def __init__(self, *, cosine_threshold: float, second_best_margin: float) -> None:
        if not -1.0 <= cosine_threshold <= 1.0:
            raise ValueError("cosine_threshold must be in [-1, 1]")
        if not 0.0 <= second_best_margin <= 2.0:
            raise ValueError("second_best_margin must be in [0, 2]")
        self.cosine_threshold = cosine_threshold
        self.second_best_margin = second_best_margin

    def match(self, query: np.ndarray, templates: Sequence[TemplateRecord]) -> MatchResult:
        if not templates:
            return MatchResult(False, None, None, None, -1.0, -1.0, "no_templates")

        ranked = rank_identity_matches(query, templates)
        if not ranked:
            return MatchResult(False, None, None, None, -1.0, -1.0, "dimension_mismatch")

        best_score, best_template = ranked[0]
        second_best = ranked[1][0] if len(ranked) > 1 else -1.0
        if best_score < self.cosine_threshold:
            return MatchResult(False, None, None, None, best_score, second_best, "below_threshold")
        if len(ranked) > 1 and best_score - second_best < self.second_best_margin:
            return MatchResult(False, None, None, None, best_score, second_best, "ambiguous_match")
        return MatchResult(
            True,
            best_template.person_id,
            best_template.display_name,
            best_template.template_id,
            best_score,
            second_best,
            "matched",
        )
