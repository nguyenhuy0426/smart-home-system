#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
cd "$ROOT"
.venv/bin/python -m compileall -q src
.venv/bin/pytest -q
.venv/bin/face-access --config config.yaml validate-assets
PYTHONDONTWRITEBYTECODE=1 .venv/bin/python scripts/inference_smoke.py \
  --config config.yaml
