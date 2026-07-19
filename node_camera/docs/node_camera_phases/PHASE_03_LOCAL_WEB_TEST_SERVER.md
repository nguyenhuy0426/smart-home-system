# PHASE 03 — Local Web Test Server and UI

First read:
`/home/huynn/smart_home/node_camera/watch_dog/PHASE_02_COMPLETION_REPORT.md`

Continue from the exact current tree. Do not redo completed work.

Goal: create a small local test server and simple browser UI to monitor the ESP32-CAM without gateway.

Important: browsers do not natively play RTSP. The server must ingest the ESP32-CAM RTSP stream and expose a browser-compatible preview, preferably MJPEG for the simplest local debug path. Use the lightest reliable option available on the Linux host. Prefer Python + FastAPI/Flask with FFmpeg/GStreamer subprocess integration only if those tools are actually installed. Do not add unnecessary heavy dependencies.

Create a separate local test tool under a clear path, for example:
`/home/huynn/smart_home/node_camera/tools/local_rtsp_monitor/`

UI requirements:
- HTML/CSS/JS only on the frontend.
- Simple responsive dashboard.
- Show stream preview.
- Show RTSP URL/device IP.
- Show connected/disconnected state.
- Show FPS/frames received when measurable.
- Show last error and reconnect attempts.
- Start/stop/reconnect controls.
- No fake metrics.

Server requirements:
- Never hardcode secrets.
- Validate input URLs.
- Bound subprocesses, buffers, reconnect loops, and timeouts.
- Clean up child processes and sockets on exit/error.
- Log exact RTSP decode failures.
- Keep this local test server separate from production firmware/gateway code.

At phase end:
- run the server locally,
- prove that the browser preview is sourced from the actual ESP32-CAM RTSP stream,
- record commands and evidence,
- write:
`/home/huynn/smart_home/node_camera/watch_dog/PHASE_03_COMPLETION_REPORT.md`

Do not claim browser video success without a real visible preview or captured decoded frames.
