#!/usr/bin/env bash
# Host-side regression suites; no ESP32 or gateway hardware needed.
#   1. Firmware logic of each ESP32 node (CMake + CTest).
#   2. Realtime Database security rules (Firebase emulator; needs a JRE and npm).
# SKIP_RULES=1 runs only the firmware suites.
# Gateway unit tests (SmartHomeSystemUnitTests, java_test_host) need the AOSP tree:
#   atest SmartHomeSystemUnitTests
set -euo pipefail

ROOT="$(cd "$(dirname "$0")" && pwd)"
BUILD="${BUILD_DIR:-${TMPDIR:-/tmp}/smart-home-host-tests}"

for node in node_camera node_rfid_finger_print node_sensor_enviroment; do
  echo "== ${node} host tests"
  cmake -S "${ROOT}/${node}/test" -B "${BUILD}/${node}" > /dev/null
  cmake --build "${BUILD}/${node}" -j"$(nproc)"
  ctest --test-dir "${BUILD}/${node}" --output-on-failure
done

if [[ "${SKIP_RULES:-0}" == "1" ]]; then
  echo "== Realtime Database rules: skipped (SKIP_RULES=1)"
  exit 0
fi

echo "== Realtime Database rules"
cd "${ROOT}/tests/firebase_rules"
[[ -d node_modules ]] || npm ci
npx -y firebase-tools emulators:exec --only database --project demo-smarthome \
  --config ../../firebase.json "node rules.test.js"
