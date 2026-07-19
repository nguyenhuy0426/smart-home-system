# PHASE 02 — Standalone RTSP Debug

First read:
`/home/huynn/smart_home/node_camera/watch_dog/PHASE_01_COMPLETION_REPORT.md`

Continue from the exact current tree. Do not redo completed work.

Goal: verify that ESP32-CAM can stream real video over RTSP on the local network without gateway dependency.

Requirements:
- Inspect the existing RTSP implementation and preserve its real protocol/frame format.
- Do not invent RTSP/RTP packet formats, ports, timestamps, sequence rules, or JPEG framing.
- If RFC2435 JPEG/RTP is used, keep the implementation compliant with the existing verified design.
- Add bounded diagnostics for RTSP client connect/disconnect, DESCRIBE/SETUP/PLAY/TEARDOWN flow where implemented, socket errors, send failures, frame drops, latency, desync, and reconnect behavior.
- Ensure one failed/slow client cannot permanently block capture or other clients.
- Ensure frame buffers are released on every success/error path.
- Verify standalone operation with gateway disconnected.
- Check BLE Mesh/provisioning behavior and prove it does not block local RTSP readiness.

Use serial monitor plus watchdog report to capture real evidence:
- device IP,
- RTSP URL,
- frame capture count,
- transmitted frame count,
- dropped frames,
- socket/client lifecycle,
- heap trend,
- reset/watchdog state.

At phase end:
- build,
- upload,
- run real RTSP tests from the Linux host with available tools such as `ffplay`, `ffprobe`, GStreamer, or VLC,
- record exact commands and results,
- write:
`/home/huynn/smart_home/node_camera/watch_dog/PHASE_02_COMPLETION_REPORT.md`

Do not claim RTSP success without a real decoded video/frame result.
