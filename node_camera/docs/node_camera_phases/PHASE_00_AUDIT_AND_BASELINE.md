# PHASE 00 — Audit and Baseline

Work only on:
`/home/huynn/smart_home/node_camera`

Do not modify `node_sensor_enviroment` or `node_rfid_finger_print`.
Do not redo completed work. Inspect current source, git status/diff, docs, reports, codegraph, PlatformIO config, partition table, camera/RTSP/BLE/provisioning/network code, FreeRTOS tasks, timers, watchdog usage, and existing tests before editing.

Goals:
- Establish the exact current architecture and runtime flow.
- Identify what already works, what is unverified, and what blocks standalone camera operation without gateway/Wi-Fi/cloud provisioning.
- Confirm the real camera model/pins from source and board config; do not guess.
- Verify the actual ESP-IDF/PlatformIO versions and only use APIs that exist there.
- Trace camera init -> frame capture -> buffer ownership -> RTSP/session -> network transport -> gateway dependency.
- Inspect BLE Mesh/provisioning roles and ensure no network failure can block local camera capture.
- Inspect task priorities, stack sizes, core affinity, timers, blocking calls, watchdog risks, queue/buffer overflow, frame leaks, socket failures, reconnect loops, and reset paths.

Create/update:
`/home/huynn/smart_home/node_camera/watch_dog/RUNTIME_DEBUG_REPORT.md`

Record evidence, hypotheses, root causes, changes, build/upload/runtime results, and unresolved items.

At phase end:
- Run available host/unit tests.
- Build firmware.
- Do not claim hardware success without upload/runtime evidence.
- Write:
`/home/huynn/smart_home/node_camera/watch_dog/PHASE_00_COMPLETION_REPORT.md`

The next phase must read this report first and must not repeat completed work.
