#!/usr/bin/env bash
set -euo pipefail
sudo apt update
sudo apt install -y \
  build-essential curl git libglib2.0-0 libgl1 libgomp1 libomp-dev \
  python3 python3-dev python3-venv pkg-config
