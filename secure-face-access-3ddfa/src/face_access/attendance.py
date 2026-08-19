from __future__ import annotations

from datetime import datetime, timedelta


class AttendanceCooldown:
    def __init__(self, *, seconds: int) -> None:
        if seconds < 0:
            raise ValueError("seconds must be non-negative")
        self._cooldown = timedelta(seconds=seconds)
        self._last: dict[tuple[str, str], datetime] = {}

    def should_record(self, person_id: str, event_type: str, occurred_at: datetime) -> bool:
        key = (person_id, event_type)
        previous = self._last.get(key)
        if previous is not None and occurred_at - previous < self._cooldown:
            return False
        self._last[key] = occurred_at
        return True
