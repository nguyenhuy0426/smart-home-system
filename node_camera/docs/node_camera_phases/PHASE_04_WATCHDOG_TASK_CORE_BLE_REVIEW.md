# PHASE 04 — Watchdog, Task/Core, BLE Mesh, and Stability Review

First read:
`/home/huynn/smart_home/node_camera/watch_dog/PHASE_03_COMPLETION_REPORT.md`

Continue from the exact current tree. Do not redo completed work.

Goal: validate long-running stability and interactions between camera capture, RTSP/network service, BLE Mesh/provisioning, timers, and FreeRTOS tasks.

Review and verify with runtime evidence:
- task priorities,
- stack high-water marks where practical,
- core affinity,
- blocking waits,
- camera frame-buffer lifecycle,
- queue/buffer pressure,
- heap trend/minimum heap,
- task watchdog configuration,
- reset reasons,
- timer callbacks,
- BLE/Wi-Fi coexistence,
- provisioning callbacks,
- socket/reconnect backoff,
- slow-client handling.

Do not pin tasks to cores or change priorities without evidence. Do not add watchdog resets as a substitute for root-cause fixes.

Run extended serial/runtime tests long enough to detect leaks or starvation. Verify that:
- camera keeps capturing,
- RTSP can recover from client disconnect/reconnect,
- gateway absence does not break local streaming,
- BLE/provisioning does not block capture,
- no panic/reset loop/watchdog failure occurs.

Update:
`/home/huynn/smart_home/node_camera/watch_dog/RUNTIME_DEBUG_REPORT.md`

At phase end write:
`/home/huynn/smart_home/node_camera/watch_dog/PHASE_04_COMPLETION_REPORT.md`
