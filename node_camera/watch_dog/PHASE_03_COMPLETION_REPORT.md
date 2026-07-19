# Phase 03 Completion Report

- Evidence date: 2026-07-17 (Asia/Ho_Chi_Minh, UTC+07:00)
- Repository scope: `/home/huynn/smart_home/node_camera` only
- Physical camera port: `/dev/ttyUSB0`
- Verified camera MAC: `c8:c9:a3:fa:4d:fc`
- Fresh DHCP address: `192.168.16.120`
- Result: **PASS — Phase 03 complete; Phase 04 not started**

## Scope and safety result

- `/dev/ttyUSB1` was never opened, monitored, reset, probed, uploaded to, or
  otherwise accessed.
- `node_sensor_enviroment`, `node_rfid_finger_print`, and sibling projects were
  not modified.
- Camera firmware source was not changed. No firmware build, upload, NVS erase,
  or NVS write was performed because the fresh physical media checks passed.
- The only serial flash read was the existing 16 KiB NVS partition, used to
  supply the already-provisioned camera key to no-echo host prompts. It existed
  only in a mode-0700 directory on RAM-backed `/dev/shm`; the file was mode
  0600, overwritten, unlinked, and verified absent at the end.
- The key was never put in argv, an environment variable, a URL, HTML,
  JavaScript, a repository file, a report, or host output.

## Final architecture

```text
ESP32-CAM authenticated RTSP control (one TCP session)
  OPTIONS -> DESCRIBE -> SETUP -> PLAY -> session OPTIONS -> TEARDOWN
                     |
                     +-> UDP RTP/JPEG payload 26
                           -> rtpjitterbuffer (bounded latency/drop)
                           -> rtpjpegdepay
                           -> jpegparse
                           -> appsink (max-buffers=1, drop=true)
                           -> one latest real JPEG slot (max 1 MiB)
                           -> shared HTTP multipart MJPEG
                           -> bounded localhost browser clients
```

Browsers use `<img src="/stream.mjpg">`. No `rtsp://` URL is placed in a
`<video>` element. Browser connects/disconnects do not create RTSP sessions.

## Files changed

| File | Phase 03 purpose |
|---|---|
| `tools/rtsp_decode_probe.py` | Replaced a Python 3.12-incompatible buffered `/dev/tty` `r+` prompt with the already-verified low-level `os.open`/`termios` no-echo pattern. |
| `tools/local_rtsp_monitor/monitor.py` | Shared authenticated RTSP ingest, direct JPEG depay/parse pipeline, latest-frame storage, bounded MJPEG HTTP server, status/control APIs, auto-reconnect, and dashboard. |
| `tools/local_rtsp_monitor/test_monitor.py` | Host tests for JPEG-derived dimensions, credential-free dashboard/status, CSRF controls, and exact multipart JPEG framing. |
| `tools/local_rtsp_monitor/soak_test.py` | Reproducible independent JPEG decode plus RSS/thread/FD/socket soak measurement. |
| `tools/local_rtsp_monitor/README.md` | Security model, run command, routes, bounds, host checks, and soak command. |
| `watch_dog/PHASE_03_COMPLETION_REPORT.md` | This report. |

The Phase 02 mirrors were not changed. They already begin with the
authoritative 2026-07-17 physical-completion addendum and are byte-identical:

```text
SHA-256 942d562b1bca1df372d5694f9cd2549ed8e35798dd317d68433126f49be995fe
watch_dog/PHASE_02_COMPLETION_REPORT.md
docs/node_camera_phases/PHASE_02_COMPLETION_REPORT.md
```

## Source/static verification

Verified properties:

- one persistent ingest-owner thread and at most one GStreamer pipeline;
- direct RTP/JPEG depay and parsing without decode/re-encode;
- appsink queue depth one with old-buffer drop;
- exactly one application latest-frame slot with a 1 MiB size cap;
- measured FPS and frame counts are updated only by received appsink samples;
- RTSP transactions and first/subsequent-frame waits have finite timeouts;
- automatic reconnect uses a bounded 1–30 second exponential backoff;
- every session cleanup attempts TEARDOWN, stops GStreamer, closes TCP/UDP
  sockets, and clears the active-pipeline count;
- HTTP request threads are capped at 16 and MJPEG streams at 8;
- slow browser writes have a three-second socket timeout and never hold the
  ingest condition while writing;
- localhost binding is enforced; non-loopback `--host` values fail;
- control POSTs require a per-process CSRF token from the localhost page;
- authentication input is no-echo `/dev/tty` only and has no argv/environment/
  file/URL alternative;
- status reports the sanitized RTSP URL and camera IP, never the key.

## Host-test verification

Commands:

```sh
python3 -m py_compile \
  tools/rtsp_decode_probe.py \
  tools/local_rtsp_monitor/monitor.py \
  tools/local_rtsp_monitor/test_monitor.py \
  tools/local_rtsp_monitor/soak_test.py

python3 -m pyflakes \
  tools/rtsp_decode_probe.py \
  tools/local_rtsp_monitor/monitor.py \
  tools/local_rtsp_monitor/test_monitor.py \
  tools/local_rtsp_monitor/soak_test.py

python3 -m unittest tools/local_rtsp_monitor/test_monitor.py
git diff --check -- tools/rtsp_decode_probe.py tools/local_rtsp_monitor
```

Results:

- Python byte compilation: pass.
- Pyflakes: pass, zero findings.
- Unit tests: 4/4 pass.
- Monitor and soak helper `--help`: pass.
- Diff whitespace check: pass.
- Installed GStreamer 1.24.2 physically exposes `udpsrc`,
  `rtpjitterbuffer`, `rtpjpegdepay`, `jpegparse`, and `appsink`.
- Installed `rtpjpegdepay` outputs `image/jpeg`; installed `jpegparse`
  explicitly produces single-frame parsed JPEG buffers.

## Camera port and MAC verification

Read-only port gate:

```sh
stat /dev/ttyUSB0
fuser /dev/ttyUSB0
lsof /dev/ttyUSB0
udevadm info --query=property --name=/dev/ttyUSB0
readlink -f /dev/serial/by-id/usb-1a86_USB_Serial-if00-port0
```

Result:

- `/dev/ttyUSB0` existed as a character device and was unclaimed.
- The stable by-id link resolved exactly to `/dev/ttyUSB0`.
- udev reported CH340 `VID:PID=1a86:7523`.

Identity commands used installed esptool 5.2.0:

```sh
python3 -m esptool --chip auto --port /dev/ttyUSB0 \
  --connect-attempts 5 --after hard-reset chip-id

python3 -m esptool --chip esp32 --port /dev/ttyUSB0 \
  --connect-attempts 5 --after hard-reset read-mac
```

Both independently reported:

```text
Chip: ESP32-D0WDQ6-V3 revision 3.0
MAC:  c8:c9:a3:fa:4d:fc
```

No flash write command was issued.

## Fresh boot and current address

The port was opened at 115200 with DTR inactive. RTS was pulsed briefly for a
fresh normal boot, then both lines were returned inactive. The boot log showed:

- `SPI_FAST_FLASH_BOOT`, ESP-IDF 5.3.2, application at `0x10000`;
- ELF SHA-256 prefix `ac2588b4f`, matching the Phase 02 selected image;
- 8 MB PSRAM detected with 4 MB mapped;
- real OV2640 detected at SCCB `0x30`, VGA/JPEG, two PSRAM buffers;
- first real local frame 16,186 bytes at 640x480 JPEG with exact 1/1 return;
- provisioned station mode, successful Wi-Fi and service startup;
- authenticated snapshot endpoint on port 8080;
- RTSP listener on port 8554;
- current DHCP IP `192.168.16.120`.

Two `NO-SOI` driver lines occurred during Wi-Fi initialization. They caused no
public capture failure, ownership drift, service failure, or media failure.
No new firmware regression was proven, so firmware remained unchanged.

## Fresh authenticated RTSP and snapshot verification

Required RTSP command:

```sh
python3 tools/rtsp_decode_probe.py \
  --url rtsp://192.168.16.120:8554/camera \
  --duration 30
```

The first attempt stopped before network access because Python 3.12 rejected
the former buffered text `r+` `/dev/tty` stream with
`UnsupportedOperation: File or stream is not seekable`. The probe correctly
refused to fall back to echoed input. The prompt was changed to the existing
low-level no-echo termios implementation, then compile/lint and the physical
probe were rerun.

Final RTSP result:

```text
OPTIONS/DESCRIBE/SETUP/PLAY: RTSP 200
authenticated keepalives:   5
TEARDOWN:                    RTSP 200
decoded frames:              240
playback-window FPS:         7.996
inter-frame FPS:             8.011
decoded caps:                640x480 RGB
GStreamer warnings/errors:   0 / 0
result:                      PASS
```

Snapshot command:

```sh
python3 tools/snapshot_probe.py \
  --url http://192.168.16.120:8080/api/snapshot
```

Final snapshot result:

```text
HTTP 200 image/jpeg
body bytes: 10,132
SHA-256: 9c9f6ecd4faffd8b42261c4d96ae003793a6f41fe38b1d74724b087316190c7c
Pillow full decode: 640x480 RGB
```

## HTTP MJPEG verification

The monitor was run as:

```sh
python3 tools/local_rtsp_monitor/monitor.py \
  --url rtsp://192.168.16.120:8554/camera
```

It bound only `127.0.0.1:8088`. Live status showed one RTSP session, one
pipeline, 640x480 frames, approximately 8 FPS, and no error.

An independent multipart client required the exact response header:

```text
Content-Type: multipart/x-mixed-replace; boundary=frame
```

It extracted five consecutive parts at frame sequences 450–454. Every part
had `Content-Type: image/jpeg`, an explicit bounded Content-Length, a complete
part terminator, and a full Pillow 640x480 RGB decode. Four of the five JPEG
SHA-256 values were distinct, proving changing received frames rather than a
fixed fallback image.

## Browser-visible verification

Google Chrome was run in real headless browser mode against
`http://127.0.0.1:8088/` at 1440x1100. Two rendered screenshots showed:

- state `STREAMING`;
- real camera imagery in the MJPEG `<img>`;
- sanitized camera IP/RTSP URL;
- live 640x480 resolution and JPEG byte size;
- frame counts 583 and 778;
- measured FPS 8.04 and 7.96;
- one RTSP session and pipeline high-water one;
- no last error.

The camera-only rendered crop was compared independently:

```text
crop: 986x700
first SHA-256:  761e4037bc9ec44e9e7f6dbfa9726690c0314b88b858b2c91fd338e15058ab0d
second SHA-256: 9e0ec9b6afdf310a296e22ea6aefd9dfd0dcc8328124864348707dc717bb8846
changed pixels: 566,818 / 690,200 (82.124%)
RGB RMS difference: 2.835
```

This is actual browser-rendered evidence, not an inference from decoder or
HTTP logs. The temporary screenshots and browser profiles were deleted from
`/dev/shm` after inspection and verified absent.

## Multiple clients and cleanup

Three simultaneous MJPEG clients were held open; one deliberately did not read
for four seconds.

```text
MJPEG clients:                         3
RTSP sessions while clients active:   1
active ingest pipelines:              1
pipeline high-water:                  1
frames received during slow interval: 32
measured FPS under clients:            8.019
MJPEG clients after close:             0
RTSP sessions after close:             1
```

The slow client did not stall ingest. All client handlers cleaned up without a
new RTSP session or pipeline.

## Stop, start, reconnect, and network interruption

Control API result:

```text
stop: state=stopped, active pipelines=0, frames during stopped second=0
start: state=streaming, new frames received
reconnect: state=streaming, RTSP sessions advanced to 3
manual reconnect requests=1
TEARDOWN success=2/2
pipeline high-water=1
last error=None
```

For a real control-network interruption, the monitor temporarily connected
through an in-memory localhost TCP byte relay. The relay forwarded but did not
log RTSP bytes. Cutting it dropped the actual authenticated RTSP control
connection while leaving the web server running:

```text
web server responsive=true
state=reconnect_backoff
active pipelines=0
last error=RTSP TCP connection to 127.0.0.1:18554 failed: Connection refused
```

Restoring the same relay endpoint, without restarting the monitor or web
server, produced:

```text
recovered=true
state=streaming
new real frames received
RTSP sessions advanced from 1 to 2
active pipeline=1
pipeline high-water=1
```

The last real interruption error remained visible after recovery as required.
The temporary relay was then stopped and its socket was verified gone.

## Ten-minute bounded-resource soak

Command:

```sh
python3 tools/local_rtsp_monitor/soak_test.py \
  --pid 600761 --duration 600 --interval 60
```

The independent soak client parsed multipart framing and fully decoded every
received JPEG with Pillow. Eleven process/status samples were taken from 0 to
600 seconds.

| Metric | Result |
|---|---:|
| Required elapsed time | 600.0 s |
| New ingest frames | 4,774 |
| Independently decoded MJPEG frames | 4,778 |
| Unique MJPEG SHA-256 values | 2,898 |
| RSS start/final | 39,452 / 39,456 KiB |
| RSS min/max | 39,452 / 39,456 KiB |
| RSS linear slope | 0.0055 KiB/s |
| Threads min/max | 7 / 8 |
| File descriptors min/max | 14 / 14 |
| Sockets min/max | 10 / 10 |
| RTSP sessions | 1 throughout |
| Pipeline high-water | 1 |
| Latest-frame slots | 1 throughout |
| MJPEG clients after soak close | 0 |
| Reader/monitor errors | 0 / 0 |

The 4 KiB RSS band, fixed descriptor/socket counts, bounded thread count, one
latest frame, and one pipeline show no unbounded growth or zombie resource in
the required observation window.

Final explicit Stop produced state `stopped`, active pipelines zero, MJPEG
clients zero, TEARDOWN success 1/1, pipeline high-water one, and no error. The
localhost server was then terminated; port 8088 and the monitor PID were
verified absent.

## Acceptance classification

| Requirement class | Status |
|---|---|
| Source/static verified | **PASS** |
| Host-test verified | **PASS** |
| Camera port/MAC verified | **PASS** |
| Fresh RTSP/RGB and HTTP JPEG decode verified | **PASS** |
| HTTP multipart MJPEG and independent JPEG decode verified | **PASS** |
| Browser-visible changing real frames verified | **PASS** |
| Multiple/slow/disconnected browser cleanup verified | **PASS** |
| Stop/start/manual reconnect verified | **PASS** |
| Automatic interruption reconnect verified | **PASS** |
| Ten-minute RAM/thread/socket/queue soak verified | **PASS** |
| Firmware change/build/upload | **Not needed; firmware left unchanged** |

## Remaining limitations and unverified items

- Only the required localhost bind was exercised. Non-loopback serving is
  intentionally rejected and not an unverified supported feature.
- The soak duration was the required ten minutes; multi-hour or power-loss
  endurance was not performed.
- The browser evidence used installed Chrome in headless mode, not a manually
  viewed headed desktop window. It is nevertheless actual Chrome-rendered page
  and MJPEG imagery, not HTTP-only inference.
- Phase 02's intentionally unauthorized physical automatic-format branch
  remains unverified and outside Phase 03.

Phase 03 is complete. Stop here; do not start Phase 04 automatically.
