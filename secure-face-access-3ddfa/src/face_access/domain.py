from __future__ import annotations

from dataclasses import dataclass
from typing import Optional

import numpy as np


@dataclass(frozen=True, slots=True)
class BoundingBox:
    x: float
    y: float
    width: float
    height: float
    score: float = 1.0

    @property
    def x2(self) -> float:
        return self.x + self.width

    @property
    def y2(self) -> float:
        return self.y + self.height

    @property
    def area(self) -> float:
        return max(0.0, self.width) * max(0.0, self.height)


@dataclass(frozen=True, slots=True)
class TrackedFace:
    track_id: int
    box: BoundingBox


@dataclass(frozen=True, slots=True)
class TemplateRecord:
    person_id: str
    display_name: str
    template_id: str
    embedding: np.ndarray
    model_name: str = ""
    model_version: str = ""


@dataclass(frozen=True, slots=True)
class MatchResult:
    matched: bool
    person_id: Optional[str]
    display_name: Optional[str]
    template_id: Optional[str]
    best_score: float
    second_best_score: float
    reason: str


@dataclass(frozen=True, slots=True)
class MatchObservation:
    person_id: Optional[str]
    score: float
    matched: bool


@dataclass(frozen=True, slots=True)
class ConsensusDecision:
    person_id: str
    hits: int
    mean_score: float
