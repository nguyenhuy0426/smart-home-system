# Host media verification probes

## Authenticated RTSP decode probe

`rtsp_decode_probe.py` performs the firmware's real RTSP sequence over TCP:
authenticated `OPTIONS`, `DESCRIBE`, UDP `SETUP`, `PLAY`, authenticated session
`OPTIONS` keepalive, and `TEARDOWN`. RTP/JPEG payload type 26 goes directly to
an independent GStreamer pipeline:

```text
udpsrc -> rtpjitterbuffer -> rtpjpegdepay -> jpegdec -> videoconvert -> appsink
```

Only nonempty RGB samples produced after `jpegdec` are counted. The process
exits nonzero if negotiation/cleanup fails, GStreamer reports a decode error,
or no real decoded frame reaches appsink. It prints decoded frame count, FPS,
last-frame UTC time/age, decoded caps, keepalive/teardown status, warnings, and
errors. It does not generate fallback frames or synthetic metrics.

## Dependencies

On Ubuntu/Debian, the relevant packages are:

```sh
sudo apt install python3-gi gir1.2-gstreamer-1.0 \
  gstreamer1.0-plugins-base gstreamer1.0-plugins-good
```

The required elements are checked before any connection is attempted.

## Run

Use the ESP32-CAM's real local IPv4 address and configured RTSP port/path:

```sh
python3 tools/rtsp_decode_probe.py \
  --url rtsp://192.0.2.10:8554/camera \
  --duration 20
```

The displayed address is documentation-only; replace it with the device's
actual address. The probe deliberately accepts an IPv4 literal rather than a
hostname so DNS cannot make the timeout unbounded.

The 64-hex Bearer key is requested from `/dev/tty` with echo disabled. There is
no command-line, environment-variable, URL, or file option for the key, so it
does not appear in shell history or the process list. Do not redirect the key.

The default client UDP pair scan starts at `50000-50001` and tries at most 100
consecutive even/odd pairs. Every control transaction has a wall-clock timeout;
the first-frame wait and total observation duration are also bounded. Run
`python3 tools/rtsp_decode_probe.py --help` for the bounded tuning options.

## Authenticated snapshot probe

`snapshot_probe.py` performs a real HTTP `GET` for either the current live
frame at `/api/snapshot` or the latest byte-verified SD readback at
`/api/storage/latest`. It supplies the firmware's `X-SmartHome-Auth` header,
requires `HTTP 200`, `image/jpeg`, and a nonempty bounded body, then
independently verifies and fully decodes the JPEG with Pillow. The storage path
also requires `X-SmartHome-Storage-Readback: verified`. Success reports actual
dimensions, mode, byte count, and SHA-256; there is no marker-only or fallback
success path.

```sh
python3 tools/snapshot_probe.py \
  --url http://192.0.2.10/api/snapshot
```

Replace the documentation address with the ESP32-CAM's real local IPv4
address. The URL must use `http`, an IPv4 literal, and the exact
`/api/snapshot` path. Connection and whole-request deadlines are bounded, as is
the accepted response body. Pillow is required (`python3-pil` on Ubuntu/Debian).

The 64-hex authentication key is read only from `/dev/tty` with terminal echo
disabled. It cannot be provided by an argument, URL, environment variable, or
file, and diagnostics never print it. A verified JPEG is kept in memory unless
`--save PATH` is explicitly supplied; saving uses a new mode-0600 file and
refuses to overwrite an existing path. Run
`python3 tools/snapshot_probe.py --help` for timeout and body-limit options.

Exit codes are `0` for verified success, `2` for command-line usage, `3` for
URL/authentication input, `4` for network/HTTP validation, `5` for Pillow JPEG
decode validation, `6` for an explicitly requested save failure, `70` for an
unexpected internal error, and `130` for interruption.

After SD recording has produced a physically verified file, independently
decode the firmware's fresh filesystem readback rather than a host copy:

```sh
python3 tools/snapshot_probe.py \
  --url http://192.0.2.10/api/storage/latest
```

Replace the documentation address and port with the actual device values.

## Secure initial NVS provisioning

`provision_camera_nvs.py` securely collects the legitimate Wi-Fi, node,
authentication, service-port, SD recording-mode/interval, and retention values
through no-echo terminal prompts. It accepts no secret on argv and creates its
temporary CSV and 16 KiB NVS image only under RAM-backed `/dev/shm` with mode
0600. It validates that the stable CH340 by-id link still resolves exactly to
`/dev/ttyUSB0`, requires the visible word `PROVISION`, and writes only NVS
`0x9000..0xCFFF`; the application at `0x10000` is untouched.

```sh
python3 tools/provision_camera_nvs.py
```

The generated record disables web upload because no real API contract has
been authorized. It enables the requested SD policy and adds non-secret
one-shot markers so the next boot follows the production lifecycle: local
camera, real BLE readiness, application commit worker, clean Mesh/Bluedroid/
controller shutdown, irreversible BTDM release, Wi-Fi initialization, then SD
startup. If that same-boot transition cannot be queued, a bounded reboot falls
back to the already-provisioned Wi-Fi-exclusive path. Do not paste prompted
values or the authentication key into chat, shell commands, logs, or reports.

## Secure local Wi-Fi portal helpers

The temporary AP broadcasts a device-specific `NodeCam-XXXXXX` SSID. Its
24-character WPA2/WPA3 passphrase is HMAC-derived from the existing 64-hex
camera authentication key and that SSID; neither value is built into firmware,
returned by HTTP, or written to serial logs. Derive the AP passphrase through a
no-echo terminal prompt:

```sh
python3 tools/provisioning_ap_password.py --ssid NodeCam-XXXXXX
```

The result is written only to the controlling terminal so it cannot be captured
by ordinary stdout redirection. Use it to join the temporary AP, then open the
exact portal URL printed by firmware (`http://<actual-ap-ip>:<port>/provision`).

When the camera is already connected, reopen the portal through the
authenticated local endpoint. The key is again read only from a no-echo prompt:

```sh
python3 tools/provisioning_portal_activate.py \
  --url http://<device-ip>:<snapshot-port>/api/provisioning/start
```

The activation response deliberately contains the AP SSID and URL but no
password. Credential submission endpoints reject normal-LAN traffic even after
activation; they accept requests only when the accepted socket's local address
matches the actual SoftAP interface address.

Full BLE Mesh and Wi-Fi cannot coexist safely on the measured ESP32-CAM. To
request a deliberate one-shot reboot into BLE-exclusive reconfiguration mode,
use the authenticated helper below. It accepts no request body, stores only a
one-shot mode flag, and keeps the key out of argv, URLs, files, and output:

```sh
python3 tools/provisioning_ble_reboot.py \
  --url http://<device-ip>:<snapshot-port>/api/provisioning/ble-reboot
```

The one-shot flag is consumed at the next boot. Local capture starts first;
Wi-Fi remains off while BLE is active. After a valid replacement record is
committed, firmware cleanly deinitializes Mesh/Bluedroid/controller, releases
BTDM memory irreversibly for that boot, and starts Wi-Fi. A bounded reboot is
used only if that same-boot transition fails.
