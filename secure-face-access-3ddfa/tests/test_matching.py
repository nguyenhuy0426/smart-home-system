from __future__ import annotations

import numpy as np
import pytest

from face_access.domain import TemplateRecord
from face_access.matching import Matcher, normalize_embedding


def test_normalize_embedding_rejects_non_finite_or_zero_vectors() -> None:
    with pytest.raises(ValueError, match="finite"):
        normalize_embedding(np.array([1.0, np.nan], dtype=np.float32))
    with pytest.raises(ValueError, match="non-zero"):
        normalize_embedding(np.zeros(4, dtype=np.float32))


def test_matcher_accepts_best_match_when_threshold_and_margin_pass() -> None:
    matcher = Matcher(cosine_threshold=0.8, second_best_margin=0.1)
    templates = [
        TemplateRecord("p1", "Alice", "t1", normalize_embedding(np.array([1.0, 0.0]))),
        TemplateRecord("p2", "Bob", "t2", normalize_embedding(np.array([0.0, 1.0]))),
    ]

    result = matcher.match(normalize_embedding(np.array([0.99, 0.01])), templates)

    assert result.matched is True
    assert result.person_id == "p1"
    assert result.reason == "matched"


def test_matcher_rejects_ambiguous_best_and_second_best() -> None:
    matcher = Matcher(cosine_threshold=0.7, second_best_margin=0.15)
    templates = [
        TemplateRecord("p1", "Alice", "t1", normalize_embedding(np.array([1.0, 0.0]))),
        TemplateRecord("p2", "Bob", "t2", normalize_embedding(np.array([0.98, 0.2]))),
    ]

    result = matcher.match(normalize_embedding(np.array([1.0, 0.05])), templates)

    assert result.matched is False
    assert result.reason == "ambiguous_match"


def test_matcher_compares_second_best_distinct_identity() -> None:
    matcher = Matcher(cosine_threshold=0.7, second_best_margin=0.1)
    templates = [
        TemplateRecord("p1", "Alice", "t1", normalize_embedding(np.array([1.0, 0.0]))),
        TemplateRecord("p1", "Alice", "t2", normalize_embedding(np.array([0.999, 0.01]))),
        TemplateRecord("p2", "Bob", "t3", normalize_embedding(np.array([0.0, 1.0]))),
    ]

    result = matcher.match(normalize_embedding(np.array([1.0, 0.0])), templates)

    assert result.matched is True
    assert result.person_id == "p1"
    assert result.template_id == "t1"
    assert result.best_score == pytest.approx(1.0)
    assert result.second_best_score == pytest.approx(0.0)
