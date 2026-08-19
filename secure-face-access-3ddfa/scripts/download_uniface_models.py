#!/usr/bin/env python3
"""Download and pin every UniFace weight the pipeline needs into the local cache.

This is a one-time (or re-run-on-demand) bootstrap step: it needs network access
to fetch the ONNX files from UniFace's release assets. Once the files are cached
under uniface.cache_dir, the rest of the system runs fully offline, and every
load is re-verified against models/checksums.sha256 by face_access.integrity.
"""

from __future__ import annotations

import argparse
import hashlib
import subprocess
import sys
from pathlib import Path

from uniface import download_models, set_cache_dir
from uniface.constants import ArcFaceWeights, HeadPoseWeights, MiniFASNetWeights, RetinaFaceWeights

ROOT = Path(__file__).resolve().parent.parent

MODELS = [
    RetinaFaceWeights.MNET_025,
    ArcFaceWeights.MNET,
    MiniFASNetWeights.V1SE,
    MiniFASNetWeights.V2,
    HeadPoseWeights.MOBILENET_V2,
]


def _sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as handle:
        for chunk in iter(lambda: handle.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--cache-dir", type=Path, default=ROOT / "models" / "uniface_cache")
    args = parser.parse_args()

    cache_dir = args.cache_dir.expanduser().resolve()
    cache_dir.mkdir(parents=True, exist_ok=True)
    set_cache_dir(str(cache_dir))

    print(f"downloading {len(MODELS)} UniFace weight(s) into {cache_dir}")
    paths = download_models(MODELS)

    manifest_relative = Path("models") / "checksums.sha256"
    for model, path_str in sorted(paths.items(), key=lambda item: item[0].value):
        path = Path(path_str)
        digest = _sha256(path)
        relative = path.relative_to(ROOT) if path.is_relative_to(ROOT) else path
        print(f"{digest}  {relative}")
        subprocess.run(
            [str(ROOT / "scripts" / "verify_pinned_file.sh"), str(relative)],
            check=True,
            cwd=ROOT,
        )

    print(f"all weights downloaded and verified against {manifest_relative}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
