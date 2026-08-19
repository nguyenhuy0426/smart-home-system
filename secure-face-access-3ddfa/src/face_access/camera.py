from __future__ import annotations

import time
from dataclasses import dataclass
from typing import Iterator

import cv2
import numpy as np


def parse_camera_source(value: str | int) -> str | int:
    if isinstance(value, int):
        if value < 0:
            raise ValueError("camera index must be non-negative")
        return value
    stripped = value.strip()
    if not stripped:
        raise ValueError("camera source must not be empty")
    return int(stripped) if stripped.isdigit() else stripped


@dataclass(frozen=True, slots=True)
class CapturedFrame:
    image: np.ndarray
    monotonic_time: float


class OpenCvFrameSource:
    def __init__(
        self,
        source: str | int,
        *,
        width: int = 0,
        height: int = 0,
        reconnect_delay_seconds: float = 2.0,
        max_consecutive_failures: int = 10,
    ) -> None:
        self.source = parse_camera_source(source)
        self.width = width
        self.height = height
        self.reconnect_delay_seconds = reconnect_delay_seconds
        self.max_consecutive_failures = max_consecutive_failures
        self._capture: cv2.VideoCapture | None = None

    def _open(self) -> None:
        self.close()
        capture = cv2.VideoCapture(self.source)
        if self.width > 0:
            capture.set(cv2.CAP_PROP_FRAME_WIDTH, self.width)
        if self.height > 0:
            capture.set(cv2.CAP_PROP_FRAME_HEIGHT, self.height)
        capture.set(cv2.CAP_PROP_BUFFERSIZE, 1)
        if not capture.isOpened():
            capture.release()
            raise RuntimeError(f"unable to open camera source: {self.source}")
        self._capture = capture

    def frames(self) -> Iterator[CapturedFrame]:
        failures = 0
        while True:
            if self._capture is None:
                try:
                    self._open()
                except RuntimeError:
                    failures += 1
                    if failures >= self.max_consecutive_failures:
                        raise
                    time.sleep(self.reconnect_delay_seconds)
                    continue
            assert self._capture is not None
            ok, frame = self._capture.read()
            if ok and frame is not None and frame.size > 0:
                failures = 0
                yield CapturedFrame(frame, time.monotonic())
                continue
            failures += 1
            self.close()
            if failures >= self.max_consecutive_failures:
                raise RuntimeError(f"camera read failed {failures} consecutive times")
            time.sleep(self.reconnect_delay_seconds)

    def close(self) -> None:
        if self._capture is not None:
            self._capture.release()
            self._capture = None

    def __enter__(self) -> "OpenCvFrameSource":
        return self

    def __exit__(self, exc_type: object, exc: object, traceback: object) -> None:
        self.close()
