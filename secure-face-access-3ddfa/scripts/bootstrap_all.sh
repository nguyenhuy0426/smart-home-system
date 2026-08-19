#!/usr/bin/env bash
set -euo pipefail
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
"$ROOT/scripts/setup_env.sh"
"$ROOT/.venv/bin/python" "$ROOT/scripts/download_uniface_models.py"
[[ -f "$ROOT/config.yaml" ]] || cp "$ROOT/config.example.yaml" "$ROOT/config.yaml"
if [[ ! -f "$ROOT/secrets/master_key.b64" ]]; then
  "$ROOT/.venv/bin/face-access" init-key --path "$ROOT/secrets/master_key.b64"
fi
"$ROOT/.venv/bin/face-access" --config "$ROOT/config.yaml" init-db
"$ROOT/.venv/bin/face-access" --config "$ROOT/config.yaml" validate-assets
