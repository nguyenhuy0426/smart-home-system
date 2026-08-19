from __future__ import annotations

from face_access.domain import BoundingBox, MatchObservation
from face_access.tracking import IoUTracker, TemporalConsensus


def test_iou_tracker_keeps_track_for_overlapping_box() -> None:
    tracker = IoUTracker(iou_threshold=0.3, max_missed_frames=2)
    first = tracker.update([BoundingBox(10, 10, 100, 100, 0.9)])
    second = tracker.update([BoundingBox(15, 12, 100, 100, 0.9)])

    assert first[0].track_id == second[0].track_id


def test_temporal_consensus_requires_same_identity_hits() -> None:
    consensus = TemporalConsensus(window_size=5, required_hits=3)
    assert consensus.add(7, MatchObservation("p1", 0.8, True)) is None
    assert consensus.add(7, MatchObservation("p2", 0.9, True)) is None
    assert consensus.add(7, MatchObservation("p1", 0.85, True)) is None
    assert consensus.add(7, MatchObservation("p1", 0.87, True)) is None
    decision = consensus.add(7, MatchObservation("p1", 0.88, True))

    assert decision is not None
    assert decision.person_id == "p1"
    assert decision.hits == 3


def test_temporal_consensus_clears_on_unmatched_observation() -> None:
    consensus = TemporalConsensus(window_size=5, required_hits=2)
    assert consensus.add(9, MatchObservation("p1", 0.8, True)) is None
    assert consensus.add(9, MatchObservation(None, 0.2, False)) is None
    assert consensus.add(9, MatchObservation("p1", 0.82, True)) is None

    decision = consensus.add(9, MatchObservation("p1", 0.84, True))

    assert decision is not None
    assert decision.hits == 2
