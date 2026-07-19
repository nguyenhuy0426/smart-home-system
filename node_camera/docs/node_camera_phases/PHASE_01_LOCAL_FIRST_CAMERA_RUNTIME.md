# PHASE 01 — Local-First Camera Runtime

First read:
`/home/huynn/smart_home/node_camera/watch_dog/PHASE_00_COMPLETION_REPORT.md`

Continue from the exact current working tree. Do not redo completed work.

Goal: make ESP32-CAM capture and serve real frames even when gateway/cloud/provisioning is unavailable, similar to the verified local-first behavior of `node_sensor_enviroment`.

Requirements:
- Camera initialization and frame capture must not depend on gateway availability.
- Preserve security and fail-closed behavior for any remote/cloud path.
- No fake frames or synthetic sensor data.
- Network failures must not stop local capture.
- Separate local core from gateway/cloud publishing.
- Add bounded retry/backoff for camera, Wi-Fi, sockets, and RTSP clients.
- Handle frame-buffer ownership correctly; every acquired camera frame must be returned exactly once.
- Prevent queue overflow, memory leak, task starvation, blocking callback misuse, and reset loops.
- Use ESP task watchdog/timers only through real installed ESP-IDF APIs.
- Inspect whether BLE Mesh/provisioning can interfere with camera capture or network service startup; fix only verified issues.

Use serial monitoring and persistent watchdog logging to record:
- camera init result,
- capture success/failure,
- frame size/format,
- frame rate,
- free heap/min free heap,
- task/core state where useful,
- watchdog/restart cause,
- RTSP readiness,
- BLE readiness,
- gateway state.

At phase end:
- build,
- upload to the real ESP32-CAM port when available,
- capture fresh serial evidence,
- verify real frame capture without gateway,
- write:
`/home/huynn/smart_home/node_camera/watch_dog/PHASE_01_COMPLETION_REPORT.md`

Next phase reads that report and continues without repeating work.
