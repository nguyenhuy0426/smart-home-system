from __future__ import annotations

from collections import defaultdict, deque
from dataclasses import dataclass

from .domain import BoundingBox, ConsensusDecision, MatchObservation, TrackedFace


def intersection_over_union(a: BoundingBox, b: BoundingBox) -> float:
    x1 = max(a.x, b.x)
    y1 = max(a.y, b.y)
    x2 = min(a.x2, b.x2)
    y2 = min(a.y2, b.y2)
    intersection = max(0.0, x2 - x1) * max(0.0, y2 - y1)
    union = a.area + b.area - intersection
    return 0.0 if union <= 0.0 else intersection / union


@dataclass(slots=True)
class _TrackState:
    box: BoundingBox
    missed: int = 0


class IoUTracker:
    def __init__(self, *, iou_threshold: float = 0.3, max_missed_frames: int = 5) -> None:
        if not 0.0 <= iou_threshold <= 1.0:
            raise ValueError("iou_threshold must be in [0, 1]")
        if max_missed_frames < 0:
            raise ValueError("max_missed_frames must be non-negative")
        self.iou_threshold = iou_threshold
        self.max_missed_frames = max_missed_frames
        self._tracks: dict[int, _TrackState] = {}
        self._next_track_id = 1

    def update(self, boxes: list[BoundingBox]) -> list[TrackedFace]:
        unmatched_tracks = set(self._tracks)
        assignments: dict[int, int] = {}
        candidates: list[tuple[float, int, int]] = []
        for box_index, box in enumerate(boxes):
            for track_id, state in self._tracks.items():
                score = intersection_over_union(box, state.box)
                if score >= self.iou_threshold:
                    candidates.append((score, track_id, box_index))

        used_boxes: set[int] = set()
        for _, track_id, box_index in sorted(candidates, reverse=True):
            if track_id not in unmatched_tracks or box_index in used_boxes:
                continue
            assignments[box_index] = track_id
            unmatched_tracks.remove(track_id)
            used_boxes.add(box_index)

        for track_id in unmatched_tracks:
            self._tracks[track_id].missed += 1
        self._tracks = {
            track_id: state
            for track_id, state in self._tracks.items()
            if state.missed <= self.max_missed_frames
        }

        output: list[TrackedFace] = []
        for box_index, box in enumerate(boxes):
            track_id = assignments.get(box_index)
            if track_id is None:
                track_id = self._next_track_id
                self._next_track_id += 1
            self._tracks[track_id] = _TrackState(box=box, missed=0)
            output.append(TrackedFace(track_id=track_id, box=box))
        return output


class TemporalConsensus:
    def __init__(self, *, window_size: int, required_hits: int) -> None:
        if window_size <= 0:
            raise ValueError("window_size must be positive")
        if required_hits <= 0 or required_hits > window_size:
            raise ValueError("required_hits must be in [1, window_size]")
        self.window_size = window_size
        self.required_hits = required_hits
        self._history: dict[int, deque[MatchObservation]] = defaultdict(
            lambda: deque(maxlen=self.window_size)
        )

    def add(self, track_id: int, observation: MatchObservation) -> ConsensusDecision | None:
        history = self._history[track_id]
        if not observation.matched or observation.person_id is None:
            self.clear(track_id)
            return None
        if history and history[-1].person_id != observation.person_id:
            history.clear()
        history.append(observation)
        hits = len(history)
        if hits < self.required_hits:
            return None
        scores = [item.score for item in history]
        return ConsensusDecision(
            person_id=observation.person_id,
            hits=hits,
            mean_score=sum(scores) / len(scores),
        )

    def clear(self, track_id: int) -> None:
        self._history.pop(track_id, None)
