# PHASE 05 — Final Validation and Handoff

First read all previous completion reports in:
`/home/huynn/smart_home/node_camera/watch_dog/`

Continue from the exact current tree. Do not redo completed work.

Final validation goals:
- Build firmware successfully.
- Run available host/unit tests.
- Upload to the real ESP32-CAM.
- Capture fresh boot/runtime serial logs.
- Verify app partition/upload offset from the actual project configuration; do not assume values from other nodes.
- Verify real camera frame capture without gateway.
- Verify real RTSP video decoding on the Linux host without gateway.
- Verify local web monitor receives the real RTSP stream and exposes a browser-compatible preview.
- Verify BLE Mesh/provisioning does not block local camera/RTSP behavior.
- Verify no reset loop, panic, watchdog failure, memory leak trend, frame-buffer leak, or permanent reconnect loop.

Final report must separate:
- build-verified,
- test-verified,
- runtime-verified,
- physically/user-verified,
- still unverified.

Write:
`/home/huynn/smart_home/node_camera/watch_dog/FINAL_HANDOFF_REPORT.md`

Include:
1. final architecture and data flow,
2. exact files changed,
3. camera pin/config source of truth,
4. local-first behavior,
5. RTSP protocol/runtime result,
6. web monitor architecture and run commands,
7. watchdog/task/core findings,
8. BLE Mesh/gateway findings,
9. build/test/upload/runtime evidence,
10. known risks and remaining work.

Do not modify `node_sensor_enviroment` or `node_rfid_finger_print`.
Do not fake data or claim success without evidence.
