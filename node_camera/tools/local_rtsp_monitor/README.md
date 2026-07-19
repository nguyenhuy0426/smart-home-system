# Local authenticated RTSP monitor

This monitor owns one authenticated ESP32-CAM RTSP session and one bounded
GStreamer pipeline for the camera. `rtpjpegdepay` reconstructs each RFC 2435
JPEG and `jpegparse` emits one standalone JPEG per appsink sample. The process
keeps only the latest real JPEG; browser clients receive that shared frame as
HTTP multipart MJPEG and never connect to RTSP themselves.

The authentication key is accepted only from a no-echo controlling-terminal
prompt. There is no key argument, environment, URL, file, HTML, JavaScript,
status, or log path. The dashboard binds to `127.0.0.1` by default.

## Run

Use the DHCP address from a fresh camera boot:

```sh
python3 tools/local_rtsp_monitor/monitor.py \
  --url rtsp://<CURRENT_CAMERA_IP>:8554/camera
```

Then open `http://127.0.0.1:8088/` in a local browser. The browser uses an
`<img>` backed by `/stream.mjpg`; it does not attempt to use `rtsp://` in a
`<video>` element.

Routes:

- `GET /`
- `GET /stream.mjpg`
- `GET /api/status`
- `POST /api/start`
- `POST /api/stop`
- `POST /api/reconnect`

The POST controls require the per-process token embedded in the localhost
dashboard. GStreamer appsink storage is one buffer, application storage is one
latest JPEG, HTTP request threads are capped at 16, and MJPEG clients are
capped at 8. Slow browsers can temporarily retain only their own current
frame; they cannot block the ingest callback or create another RTSP session.

## Host checks

```sh
python3 -m py_compile tools/local_rtsp_monitor/monitor.py \
  tools/local_rtsp_monitor/test_monitor.py \
  tools/local_rtsp_monitor/soak_test.py
python3 -m pyflakes tools/local_rtsp_monitor/monitor.py \
  tools/local_rtsp_monitor/test_monitor.py \
  tools/local_rtsp_monitor/soak_test.py
python3 -m unittest tools/local_rtsp_monitor/test_monitor.py
```

With the monitor running, the bounded 10-minute resource/decode soak is:

```sh
python3 tools/local_rtsp_monitor/soak_test.py \
  --pid <MONITOR_PROCESS_PID> --duration 600 --interval 60
```
