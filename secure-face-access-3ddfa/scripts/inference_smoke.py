#!/usr/bin/env python3
"""Run a real RetinaFace -> ArcFace inference as a release gate."""

from __future__ import annotations

import argparse
import json
import math
from pathlib import Path

import cv2
import numpy as np

from face_access.cli import _models
from face_access.config import load_config


def run_smoke(config_path: Path, image_path: Path) -> dict[str, object]:
    config = load_config(config_path)
    analyzer, recognizer, _pad_detector = _models(config)
    frame = cv2.imread(str(image_path))
    if frame is None:
        raise RuntimeError(f"cannot read smoke image: {image_path}")

    geometries = analyzer.analyze(frame)
    if not geometries:
        raise RuntimeError("RetinaFace smoke image produced no faces")

    embedding_shapes: list[tuple[int, ...]] = []
    embedding_norms: list[float] = []
    landmark_shapes: list[tuple[int, ...]] = []
    poses: list[tuple[float, float, float]] = []
    for geometry in geometries:
        landmarks = np.asarray(geometry.landmarks)
        if landmarks.shape != (5, 2):
            raise RuntimeError(f"unexpected RetinaFace landmark shape: {landmarks.shape}")
        pose = (geometry.yaw_deg, geometry.pitch_deg, geometry.roll_deg)
        if not all(math.isfinite(value) for value in pose):
            raise RuntimeError(f"non-finite head pose: {pose}")
        embedding = recognizer.extract(frame, geometry.box, landmarks)
        if embedding.shape != (512,):
            raise RuntimeError(f"unexpected ArcFace embedding shape: {embedding.shape}")
        norm = float(np.linalg.norm(embedding))
        if not math.isclose(norm, 1.0, rel_tol=0.0, abs_tol=1e-5):
            raise RuntimeError(f"ArcFace embedding is not normalized: {norm}")
        landmark_shapes.append(tuple(landmarks.shape))
        poses.append(tuple(round(value, 2) for value in pose))
        embedding_shapes.append(tuple(embedding.shape))
        embedding_norms.append(round(norm, 6))

    return {
        "faces": len(geometries),
        "landmark_shapes": landmark_shapes,
        "poses_deg": poses,
        "embedding_shapes": embedding_shapes,
        "embedding_norms": embedding_norms,
    }


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("--config", type=Path, default=Path("config.yaml"))
    parser.add_argument(
        "--image",
        type=Path,
        default=Path("assets/smoke_face.jpg"),
        help=(
            "Path to a real face photo. Not bundled with the repository; "
            "place one at this path (or pass --image) before running the smoke test."
        ),
    )
    args = parser.parse_args()
    print(json.dumps(run_smoke(args.config, args.image), sort_keys=True))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
