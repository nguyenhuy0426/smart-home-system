#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
PROJECT_ROOT="$(dirname -- "$SCRIPT_DIR")"
DASHBOARD_ROOT="$PROJECT_ROOT/.worktrees/local-face-qa-dashboard"
PYTHON_BIN="$PROJECT_ROOT/.venv/bin/python"
FACE_ACCESS_BIN="$PROJECT_ROOT/.venv/bin/face-access"
CONFIG_PATH="$PROJECT_ROOT/config.yaml"

if [[ ! -x "$PYTHON_BIN" || ! -x "$FACE_ACCESS_BIN" ]]; then
  echo "error: missing project virtual environment; run ./scripts/setup_env.sh first" >&2
  exit 1
fi
if [[ ! -f "$CONFIG_PATH" ]]; then
  echo "error: missing $CONFIG_PATH; run ./scripts/setup_env.sh first" >&2
  exit 1
fi
if [[ ! -f "$DASHBOARD_ROOT/app/__main__.py" ]]; then
  echo "error: local dashboard worktree is missing at $DASHBOARD_ROOT" >&2
  exit 1
fi

cd "$PROJECT_ROOT"
"$FACE_ACCESS_BIN" --config "$CONFIG_PATH" validate-assets

exec env PYTHONPATH="$DASHBOARD_ROOT/src:$DASHBOARD_ROOT" "$PYTHON_BIN" -m app --config "$CONFIG_PATH" "$@"
