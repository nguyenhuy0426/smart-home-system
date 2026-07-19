# Phase 02 Completion Report


> 2026-07-17 production Architecture A physical completion addendum — this
> section supersedes older Phase 02 blocker, storage-write, artifact, and media
> statements where values differ. Phase 03 was not started. The 64 GB card was
> not formatted, and the automatic-format recovery branch remains deliberately
> unverified on physical media because erase authorization was not given.

## Production outcome

The already-provisioned production boot now follows the required sequence:
local OV2640 capture, proof that Bluetooth is inactive, irreversible BTDM
release, Wi-Fi initialization, real Got-IP, HTTP, RTSP, SD, then optional
diagnostics. BLE Mesh is not initialized on this path. Physical boot logs show
internal heap increasing from 133,083 bytes before release to 201,283 bytes
after release; after Wi-Fi initialization it was 70,939 bytes with a 68,903-byte
minimum. After HTTP, RTSP, SD, and diagnostics were active, current internal
heap was about 50.9 KiB and the observed minimum was 40,443 bytes. Every
required and optional task started.

The unprovisioned/reconfigure source path keeps Wi-Fi off through camera-local
startup, BLE readiness, validated NVS commit, complete Mesh/Bluedroid/controller
shutdown, and the same idempotent memory-release helper. The paired one-shot
markers are consumed in one NVS transaction so a stale commit marker cannot
strand station boot. A failed same-boot transition has a bounded reboot/degraded
path. This path is source/build verified in this run; the physical node stayed
in its required already-provisioned normal mode.

## SD correction and physical evidence

The first physical storage run isolated `fdopen()` returning `errno=88`
(`ENOSYS`) in this ESP-IDF/newlib configuration. The write path now stays on
the supported descriptor VFS API: bounded full `write`, `fsync`, `close`,
collision-safe rename, then byte-for-byte readback. The rebuilt firmware
produced four scheduled writes and four verified readbacks with zero open,
short-write, fsync, close, rename, or readback failures. At the same checkpoint
the sink had completed 161 bounded jobs with no sink, queue, paused, or drained
failure, and framebuffer ownership remained 198 acquired / 198 returned /
zero outstanding / zero release errors.

A later fresh boot found 140 camera-owned JPEGs (1,304,984 bytes), mounted the
card in one-bit mode, and completed the next scheduled real write/readback.
The ownership marker was present, minimum free reserve was 64 MiB, retention
was 512 MiB, and `auto_format=0`. Format attempt/success/failure counters stayed
`0/0/0`; no file outside the camera-owned directory was touched.

## Authenticated media verification

The current DHCP address was read from the final boot log as
`192.168.16.120`; it was not assumed from an older run.

- Unauthenticated snapshot access returned HTTP 401 with
  `WWW-Authenticate: SmartHomeKey`.
- Final live snapshot: HTTP 200, 9,113 bytes, SHA-256
  `e7318344c491641ff1c9c7fb1a7e3ed26d0da9619211c587abe3d7c155e64236`,
  independently decoded by Pillow as 640x480 RGB.
- Final stored readback: HTTP 200, verified-readback header, 9,092 bytes,
  SHA-256
  `35c2e81667fcd9b37671aa86a80fb271dc56e2664bd1aa540772c87488e29062`,
  independently decoded by Pillow as 640x480 RGB.
- Required 30-second RTSP probe: OPTIONS, DESCRIBE, SETUP, PLAY, five
  authenticated keepalives, 215 real decoded 640x480 RGB frames, 7.153 FPS
  over the playback window, and successful TEARDOWN. GStreamer reported zero
  warnings and zero errors.
- One earlier live-snapshot attempt closed before its declared body length.
  An immediate retry and the final post-reset probe both passed; local capture,
  RTSP, and SD continued. This isolated transient is retained as reliability
  evidence rather than hidden.

No camera key was printed or stored persistently. Each read-only NVS dump used
to drive the no-echo probes existed only under mode-0700 RAM-backed `/dev/shm`,
was overwritten, unlinked, and verified absent.

## Final build and upload evidence

- ESP-IDF 5.3.2 / PlatformIO build: RAM 86,756 / 327,680 bytes (26.5%);
  application 1,681,452 / 2,031,616 bytes (82.8%).
- Host protocol/policy tests: 1/1 passed; `git diff --check` passed.
- `firmware.bin`: 1,681,824 bytes, SHA-256
  `40aa5017b37843e755f9bf11361af10face38887170331cce5aecfa79dc37126`.
- `firmware.elf`: 15,370,924 bytes, SHA-256
  `ac2588b4fde423be5f3ed9a44be90b0e3ac1a54b14f2e639fce634f2009f2ef4`;
  physical boot reported ELF prefix `ac2588b4f`.
- Before upload, the CH340 by-id path resolved exactly to `/dev/ttyUSB0`,
  VID:PID was `1a86:7523`, and no process owned the port. Upload succeeded
  without erasing NVS. Boot confirmed NVS at `0x9000` and the application at
  `0x10000`.



> 2026-07-16 final storage/coordinator addendum — this section supersedes
> every older storage, artifact, and selected-image statement below where
> values differ. Phase 02 is still BLOCKED, Phase 03 has not started, and
> neither sibling firmware project nor /dev/ttyUSB1 was accessed.

## Current implementation and input gate

The production image now contains the bounded runtime coordinator, capture-task
watchdog participation, a latest-frame PSRAM cache, a real independent SD_MMC
worker, authenticated live/stored JPEG endpoints, and a secure no-echo NVS
provisioning tool.

The remaining physical camera work legitimately requires:

1. Wi-Fi, node/service, camera-key, SD mode/interval, and retention values
   entered locally with python3 tools/provision_camera_nvs.py. Secrets must not
   be pasted into chat or shell commands.
2. A real web-upload API contract before upload transport can be enabled.

Until item 1 is supplied, the firmware deliberately leaves the inserted card
unmounted and unmodified and keeps Wi-Fi, snapshot, RTSP, and stored-JPEG HTTP
unbound. No SD, network, or decode success is claimed.

Implemented:

- Explicit bounded lifecycle: boot, local camera, BLE bootstrap, configuration
  committed, BLE shutdown, Wi-Fi start/wait-IP, network ready, plus degraded.
  Invalid transitions, waits, timeouts, and forward progress are reported.
- The camera task is the sole driver-framebuffer owner and subscribes to the
  installed five-second task watchdog. It validates a real VGA JPEG, copies to
  bounded PSRAM, returns the exact driver buffer immediately, and never waits
  on a sink.
- The latest frame owns one reference; each enabled sink gets its own queue
  reference. Sink queues are depth two and the unique retained-JPEG cap is
  1 MiB. Drops, allocations, queue high-water, bytes, latency, and results are
  counted. Snapshot and RTSP copy only from this cache.
- Installed ESP-IDF 5.3.2 source confirms SDMMC slot 1 uses CLK14, CMD15, D0=2,
  D1=4, D2=12, D3=13. GPIO4 is the flash-LED/D1 conflict. Production uses
  one-bit CLK/CMD/D0, 10 MHz, pull-ups, disk-status checks, bounded mount retry,
  and format_if_mount_failed=false.
- SD writes use collision-safe 8.3 temp/final names, full write, fflush, fsync,
  close, rename, byte-for-byte readback, retention, free-space reserve, and
  bounded removal/remount handling. Event mode rejects without an event-source
  contract.
- Installed FatFS has FF_FS_EXFAT=0. If the 64 GB card returns an unsupported
  filesystem ESP_FAIL, firmware reports the exact result, never formats, and
  permanently stops that worker.
- Authenticated GET /api/storage/latest rereads the latest verified file and
  sets X-SmartHome-Storage-Readback: verified. The host probe requires that
  header and a full independent Pillow verify/reopen/load/pixel decode.
- Web upload stays fail-closed; no URL, schema, authentication, retry, or
  success contract was invented.
- The provisioning tool accepts no secret on argv, verifies the CH340 by-id
  link resolves exactly to /dev/ttyUSB0, creates its 16 KiB NVS image only in
  RAM-backed /dev/shm mode 0600, requires PROVISION confirmation, and writes
  only NVS at 0x9000. One-shot markers make the next boot pass real BLE
  readiness and the application commit worker before clean BLE shutdown, BTDM
  release, Wi-Fi initialization, and deferred SD startup.
- BLE readiness now waits on the real asynchronous Mesh-ready state for at
  most 3 seconds. The BLE worker keeps its busy flag through the complete
  commit/transition, so a second callback cannot replace the active job.

## Fresh build and physical evidence

- PlatformIO SUCCESS: ESP-IDF 5.3.2, RAM 86,612/327,680 bytes (26.4%), flash
  1,674,832/2,031,616 bytes (82.4%).
- CTest passed 1/1. Python byte-compile, pyflakes, helper help, exact-URL smoke,
  and git diff --check all passed.
- Final firmware.bin: 1,675,200 bytes, SHA-256
  8f37fc1055d2d3b2f2801042ea879b8ab587473038a912876233d57d31a0b7ea.
  Final firmware.elf: 15,351,628 bytes, SHA-256
  d366827343288a7ead92ca4a8a04760e672f20ad1ba364149a90e567bf19169c.
- Before upload the stable by-id link resolved to /dev/ttyUSB0; udev reported
  CH340 VID:PID 1a86:7523 and no process owned it. Upload returned success.
  Boot confirmed NVS at 0x9000, ota_0/application at 0x10000, and booted ELF
  prefix d36682734.
- The real OV2640 was detected at SCCB 0x30. First frame was an 18,276-byte
  640x480 JPEG with valid markers and exact 1/1 ownership.
- Real BLE readiness completed inside the bounded gate. One EV-EOF-OVF and two
  NO-SOI driver lines appeared only during BLE startup and caused no public
  capture failure or recovery.
- At 32.288 seconds: 149 successes, zero failures, 149 acquired/149 returned,
  zero outstanding/release errors/recovery, and 4.88–4.98 FPS.
- Watchdog totals: one successful subscription, 296 successful resets, zero
  errors. Coordinator invalid transitions: zero. Pipeline: 149 latest updates,
  zero invalid/queue/retained/allocation drops, 9,650 bytes retained of 1 MiB.
- Current/minimum internal heap was 79,427/70,135 bytes. Camera task stack HWM
  was 1,056 bytes; BLE worker HWM was 4,748 bytes. No panic, brownout,
  watchdog event, autonomous reset, or heap decline was observed.
- Runtime truthfully reported unprovisioned NVS, no IP/server, and zero SD
  counters. The inserted card was not mounted, read, written, formatted, or
  erased because no authorized recording policy exists.

## Current acceptance classification

| Requirement | Status |
|---|---|
| Build, host tests, secure helpers | Host/build verified |
| Local JPEG, ownership, watchdog, BLE-ready regression | Physically verified |
| Pin/API/no-format/bounded SD logic | Installed-source/build verified |
| Production BLE commit/shutdown/release | Blocked pending secure values |
| Physical SD write/readback and independent decode | Blocked/unverified |
| Got-IP, portal, snapshot, RTSP/RGB decode | Blocked/unverified |
| Reconnect and slow/two-client pressure | Blocked/unverified |
| Web upload | Blocked pending API contract |
| Oscilloscope/logic-analyzer | Not performed/unverified |

Next, run the no-echo provisioning tool locally and report only that it
succeeded. The camera must then pass the full physical SD/network/decode/
reconnect/pressure/soak gate before environment-node or cross-node work begins.

> 2026-07-16 resource-audit addendum: physical A/B testing rejected both
> simultaneous BLE/Wi-Fi startup orders. BLE-first left only 451 bytes minimum
> internal heap and Wi-Fi allocated 0/10 static RX buffers; Wi-Fi-first left
> about 6.2 KiB and BLE controller initialization failed. Clean BLE deinit
> without static release let Wi-Fi start but left 5,843 bytes minimum and
> stopped camera progress at its safety floor. The only stable transition was
> camera -> BLE bootstrap -> preserved Mesh deinit -> irreversible BTDM memory
> release -> Wi-Fi: 56,375 bytes minimum internal heap and 4.99 FPS with exact
> framebuffer ownership. The restored normal image includes bounded runtime
> event coordination and a disabled future-sink pipeline (queue 2, 192 KiB
> retained cap); physical BLE-bootstrap runtime reached 151/151 frames at
> 4.92-4.99 FPS with zero copies, drops, or retained sink bytes. Phase 02 remains
> blocked on legitimate provisioning/network/decode inputs; Phase 03 was not
> started.

## Result

**BLOCKED — Phase 02 acceptance is not complete.**

The Phase 02 firmware changes, host protocol tests, host decode tooling, build,
physical upload, and a bounded physical camera-only run are complete. The
flashed image is stable and preserves the Phase 01 local-first behavior.

The required standalone network acceptance cannot be executed because the
physical ESP32-CAM still has no complete authorized provisioning record in
NVS. The normal upload intentionally preserved NVS, no approved provisioning
payload or NVS image is present in scope, and this firmware does not invent a
SoftAP fallback. Consequently the device has no real IPv4 address, snapshot
URL, or reachable RTSP URL. No credential, key, address, decoded frame, or
network success was fabricated.

Per the sequencing gate, Phase 03 was not started. This report uses the
required completion-report filename but records a blocker, not completion.

## Scope and preserved baseline

- All work remained under `/home/huynn/smart_home/node_camera`.
- Phase 00 and Phase 01 were not redone.
- The physical port remained `/dev/ttyUSB0`; its CH340 by-id link was checked
  to resolve to that same device before upload.
- The application remains in `ota_0` at `0x10000`; the partition layout and
  effective ten-socket limit were not expanded.
- Real OV2640 VGA/JPEG capture, exact acquire/return ownership, the local-first
  runtime, the corrected provisioning-only BLE composition, and all Phase 01
  diagnostics were preserved.
- Camera, BLE, Wi-Fi, and server priorities and affinities were not changed.
- Existing Bearer/snapshot authentication remains fail-closed. No password,
  SSID, authentication key, host Wi-Fi profile name, or other secret was read,
  logged, hardcoded, or placed in a command line.
- No fake frame, fallback frame, synthetic network state, synthetic metric, or
  protocol-success path was added.

## Exact root causes and corrections

| Finding | Exact root cause | Phase 02 correction/status |
|---|---|---|
| Wi-Fi reconnect could stop permanently | The former one-shot retry task still owned its handle when it called `esp_wifi_connect()`. A disconnect arriving in that interval saw a task as already scheduled and could lose the retry event. | Replaced it with one persistent retry owner, synchronized event bits, 1–60 second backoff, bounded 15-second result windows, and counters. Immediate connect failures and disconnect events converge on the same worker. |
| First server startup could wait forever | `main.c` polled indefinitely for the first Got-IP event. | Added observable 10-second Got-IP windows and bounded 1–30 second server-start backoff while local capture continues. Services start only after a real Got-IP observation. |
| RTSP readiness could be false-positive and permanent | Initial listener bind/listen happened asynchronously after `camera_server_start()` returned, and a fatal listener/accept error ended the task without recovery. | Initial bind/listen is synchronous; the listener records failures and retries fatal listener faults with 500–8000 ms backoff. Readiness fields describe actual bound state. |
| A slow client could retain scarce resources indefinitely | RTSP control sends had no send timeout; playing sessions refreshed activity from their own transmitted frames; public pre-auth OPTIONS could hold a slot. | Required receive/send timeouts are installed and checked, send/receive errors close the session, unauthenticated OPTIONS cannot refresh liveness, and only client control activity refreshes the session timeout. |
| Network transmission retained the camera lease | Snapshot and RTP paths held the real driver framebuffer and capture mutex while performing network sends. | Each consumer copies the validated real JPEG into bounded PSRAM, returns the exact driver framebuffer, and only then sends. All inspected success/error paths release the lease; no synthetic payload is substituted. |
| Two RTSP clients plus HTTP could exceed ten sockets | RTSP can own seven descriptors; HTTPD plus an unconstrained HTTP client pool could exceed `CONFIG_LWIP_MAX_SOCKETS=10`. | HTTP is limited to one active snapshot client: seven RTSP descriptors + two persistent HTTPD descriptors + one snapshot client equals ten. Socket/slot high-water, allocation failures, collisions, and cleanup are counted. |
| Network/media behavior was not diagnosable | Client method flow, server restarts, drops, send latency, socket use, and Wi-Fi retry state were not exposed. | Added bounded Wi-Fi, listener/server, method/auth, snapshot, RTP packet/byte/frame/drop, send failure/latency, socket/client/slot, ownership, heap, and stack counters without logging secrets. |
| Standard FFmpeg could not safely supply the custom RTSP Bearer header | Installed FFmpeg's generic header option does not add the required header to RTSP control requests; weakening auth would violate the task. | Added a bounded host RTSP controller that prompts on `/dev/tty` with echo disabled, performs the authenticated sequence, and sends UDP RTP/JPEG to an independent GStreamer decoder. |
| Physical RTSP acceptance cannot begin | The real device reports `config_provisioned=0`; no authorized nine-field configuration/NVS image is available. A normal firmware upload does not write NVS at `0x9000`. | External blocker. Preserve fail-closed behavior and wait for authorized provisioning. Do not invent credentials, infer host profile secrets, or add AP mode. |

## Implemented architecture

```text
local camera runtime (always active)
  -> acquire a real OV2640 framebuffer
  -> validate VGA/JPEG metadata and SOI/EOI
  -> return the exact framebuffer
  -> continue independently of NVS, BLE, Wi-Fi, IP, gateway, or clients

complete authorized NVS record only
  -> Wi-Fi STA manager and persistent retry worker
  -> real Got-IP observation
  -> bounded server supervisor
       -> authenticated GET /api/snapshot (one HTTP client)
       -> RTSP listener (two client slots)
            OPTIONS -> DESCRIBE -> SETUP -> PLAY -> RTP/JPEG -> TEARDOWN
       -> network consumers copy a real JPEG, return the driver lease,
          then perform bounded socket sends
```

The existing RFC 2435 packetizer and payload type 26 design were preserved.
No RTP framing, timestamp, sequence, port, SDP, or JPEG rule was invented.

## Files changed during Phase 02

| File | Phase 02 purpose |
|---|---|
| `include/wifi_manager.h` | Bounded connection API and Wi-Fi statistics |
| `src/wifi_manager.c` | Persistent retry owner, event synchronization, backoff, failure handling, and counters |
| `include/camera_server.h` | Detailed server/network/media statistics and actual bound-state reporting |
| `src/camera_server.c` | Listener recovery, socket bounds, liveness/auth flow, PSRAM-copy ownership, diagnostics, and socket budget |
| `src/main.c` | Bounded Got-IP/server supervisor while local capture remains independent |
| `src/camera_runtime.c` | Periodic Wi-Fi, server, media, socket, heap, stack, and ownership telemetry |
| `test/test_camera_protocol.c` | Method/header/parser, RFC 2435 boundary, sender-failure, malformed-JPEG, and state tests |
| `tools/rtsp_decode_probe.py` | Secure authenticated RTSP control plus independent GStreamer RTP/JPEG decode probe |
| `tools/snapshot_probe.py` | Secure authenticated HTTP snapshot probe plus full independent Pillow JPEG decode |
| `tools/README.md` | Host probe dependencies, security properties, and commands |
| `watch_dog/RUNTIME_DEBUG_REPORT.md` | Continuous Phase 02 implementation/build/physical/blocker evidence |
| `docs/node_camera_phases/PHASE_02_COMPLETION_REPORT.md` | This acceptance/blocker report |
| `watch_dog/PHASE_02_COMPLETION_REPORT.md` | Watchdog-side copy of the Phase 02 acceptance/blocker report |

Other dirty files in the cumulative worktree belong to the preserved Phase 01
implementation. They were not reverted or overwritten.

## Host build and test evidence

Firmware build against the installed toolchain:

```sh
/home/huynn/.platformio/penv/bin/pio run -e esp32cam
```

```text
PlatformIO 6.1.19
Espressif32 platform 53.3.11
ESP-IDF 5.3.2
esptool 4.8.5
Result: SUCCESS
RAM:   83,508 / 327,680 bytes (25.5%)
Flash: 1,575,724 / 2,031,616 bytes (77.6%)
```

Host protocol suite:

```sh
cmake -S test -B test/build
cmake --build test/build --clean-first
ctest --test-dir test/build --output-on-failure
```

```text
1/1 camera_protocol_tests passed
100% tests passed, 0 failed
```

The expanded suite covers OPTIONS, DESCRIBE, SETUP, PLAY, TEARDOWN, unknown
methods, duplicate/invalid and maximum-length headers, session/authorization
boundaries, RFC 2435 one/multi-packet boundaries, sender failures, malformed
JPEG structures, and packetizer state on failure.

Host decode-probe validation completed without claiming a device stream:

```sh
python3 -m py_compile tools/rtsp_decode_probe.py
python3 -m pyflakes tools/rtsp_decode_probe.py
python3 tools/rtsp_decode_probe.py --help
python3 -m py_compile tools/snapshot_probe.py
python3 -m pyflakes tools/snapshot_probe.py
python3 tools/snapshot_probe.py --help
```

- URL/SDP/parser smoke checks passed.
- Installed GStreamer 1.24.2 provides `udpsrc`, `rtpjitterbuffer`,
  `rtpjpegdepay`, `jpegdec`, `videoconvert`, and `appsink`.
- A real bound UDP socket was handed to the pipeline; element construction,
  PLAYING transition, and bounded shutdown passed.
- The probe can return success only after the complete authenticated control
  sequence, at least one RGB sample produced after `jpegdec`, an authenticated
  keepalive, and successful TEARDOWN. There is no fallback source.
- These checks verify host capability and probe logic only. They are not a
  decoded ESP32-CAM result.
- The snapshot probe's offline URL/header checks, valid full Pillow decode,
  invalid-JPEG rejection, body/dimension caps, and exclusive mode-0600 save
  path checks passed. It requires HTTP 200, `image/jpeg`, a nonempty bounded
  body, `Image.verify()`, reopen/load, and decoded pixel access before success.

`git diff --check -- node_camera` also passed.

## Build artifacts and physical upload

Current artifacts used for the flashed Phase 02 image:

| Artifact | Bytes | SHA-256 |
|---|---:|---|
| `bootloader.bin` | 26,992 | `399217fb9e3afabd90fd85fe929ba201c1debbdb32a05850022c5b12e107fca3` |
| `partitions.bin` | 3,072 | `34e04cbdd359dc4d3cfc3b0237762da1d3a0d8cf8aa729280eecfbaae9fb9ddb` |
| `firmware.bin` | 1,576,096 | `971caf03f963ff67c33f3c4b05820e773d8499369393cb7ec1a28e1f53e98e00` |
| `firmware.elf` | 14,525,520 | `9629ed48cc22bd8e0fbd26f1ada64d9c8020e99a4221ba8c07498ddb31958968` |

Physical upload command:

```sh
/home/huynn/.platformio/penv/bin/pio run -e esp32cam -t upload --upload-port /dev/ttyUSB0
```

The command exited successfully through esptool 4.8.5. Its image mapping was:

```text
0x00001000  bootloader.bin   26,992 bytes
0x00008000  partitions.bin    3,072 bytes
0x0000d000  otadata image     8,192 bytes
0x00010000  firmware.bin  1,576,096 bytes
```

NVS at `0x00009000` was neither erased nor written. The physical boot log then
confirmed loading the application from `0x10000`.

Effective partition layout:

```text
nvs      data/nvs   0x00009000  0x00004000
otadata  data/ota   0x0000d000  0x00002000
phy_init data/phy   0x0000f000  0x00001000
ota_0    app/ota_0  0x00010000  0x001f0000
ota_1    app/ota_1  0x00200000  0x001f0000
```

`partitions.csv` is selected by `platformio.ini`, but an ancestor `*.csv`
ignore rule currently leaves this local file untracked. That is a reproducible
build/handoff risk; it was not silently changed during this blocked phase.

## Physical runtime evidence from the flashed Phase 02 image

The serial monitor was bounded and did not supply or alter provisioning. Host
DTR/RTS manipulation produced two early `POWERON_RESET` lines while selecting
normal boot; those resets were host-induced. The second complete boot is the
measurement window. No later autonomous reset occurred.

Verified boot and device facts:

- ESP-IDF 5.3.2 bootloader, 4 MB flash, 160 MHz CPU.
- 8 MB PSRAM detected with 4 MB mapped.
- Application loaded from `0x10000`.
- Real OV2640 detected at SCCB address `0x30`.
- Two 61,440-byte PSRAM camera framebuffers initialized in VGA/JPEG mode.
- First application frame: 16,562 bytes, 640x480 JPEG, valid metadata and
  SOI/EOI markers, exact acquire/return ownership.
- Corrected BLE composition became ready and provisioning remained enabled.
  Error 4359 and `Invalid adv queue` did not recur.
- During BLE startup, one visible `EV-EOF-OVF` and one `NO-SOI` line occurred.
  They did not recur after BLE-ready in this no-Wi-Fi run and caused no public
  capture failure. Scheduling was therefore preserved.
- Runtime truthfully reported `config_provisioned=0`, Wi-Fi uninitialized,
  IPv4 `none`, server not started, snapshot not bound, RTSP not bound, and zero
  network/media/socket counters.

Bounded runtime samples:

| Firmware uptime | Capture success/failure | Acquired/returned/outstanding | Window FPS |
|---:|---:|---:|---:|
| 12.145 s | 51 / 0 | 51 / 51 / 0 | 4.94 |
| 22.255 s | 101 / 0 | 101 / 101 / 0 | 4.94 |
| 42.475 s | 201 / 0 | 201 / 201 / 0 | 4.94 |
| 62.695 s | 301 / 0 | 301 / 301 / 0 | 4.94 |
| 82.915 s | 401 / 0 | 401 / 401 / 0 | 4.94 |
| 103.135 s | 501 / 0 | 501 / 501 / 0 | 4.94 |
| 123.355 s | 601 / 0 | 601 / 601 / 0 | 4.94 |

At the final sample:

```text
capture_success=601  capture_failure=0
fb_acquired=601      fb_returned=601
fb_outstanding=0     release_errors=0  ownership_ok=1
recovery_attempts=0
heap_current=4,164,148  heap_minimum=4,154,808
internal_heap_current=97,115  internal_heap_minimum=87,687
camera_runtime_stack_hwm=1,652 bytes
wifi_init=0  ipv4=none  server_started=0
snapshot_bound=0  rtsp_bound=0  rtsp_owned_sockets=0
```

Real frame lengths varied with the physical scene, approximately 14.2–15.6
KiB in the sampled steady-state lines. Current heap remained exactly flat at
every periodic post-startup sample. No capture recovery, framebuffer ownership
drift, panic, abort, brownout, task-watchdog event, heap decline, or autonomous
reboot was observed.

This run proves the Phase 02 source did not regress local capture. Because
there was no IP path, it does not verify snapshot or RTSP operation.

## Phase 02 acceptance matrix

| Required acceptance evidence | Status | Evidence |
|---|---|---|
| Preserve local real capture through network failure | **Physically verified** | 601/601 real acquisitions/returns, zero failures/outstanding, stable heap with no network |
| Fix Wi-Fi retry race and bound first-IP/server waits | **Host/static verified** | Persistent retry owner, synchronized bits, bounded waits/backoff, successful ESP-IDF build |
| Start services only after real Got-IP | **Host/static verified** | Supervisor gate and bound-state code; no-Got-IP hardware run correctly kept both services stopped |
| Preserve authentication/fail-closed behavior | **Host/test/static verified** | Protected-method/parser tests and constant-time configured-key comparison; no bypass added |
| Real device IPv4 and RTSP URL | **Blocked/unverified** | Physical NVS record incomplete; Wi-Fi never initialized |
| OPTIONS/DESCRIBE/SETUP/PLAY/TEARDOWN on hardware | **Blocked/unverified** | No reachable RTSP endpoint |
| Real RTP/JPEG delivery and independent decoded frame | **Blocked/unverified** | GStreamer host path is ready, but zero device network frames were available |
| Authenticated snapshot and independent JPEG decode | **Blocked/unverified** | Snapshot server correctly remained unbound without Got-IP |
| Disconnect/reconnect, slow-client, slot/socket release | **Blocked/unverified physically** | Error paths and counters are source/test verified only |
| Standalone RTSP with gateway disconnected | **Blocked/unverified** | Local capture is gateway-independent, but Wi-Fi configuration is absent |
| BLE/Wi-Fi/RTSP coexistence and post-BLE camera warnings | **Blocked/unverified under radio load** | BLE/no-network boot observed; no Wi-Fi/RTSP load was possible |

The Phase 02 gate therefore fails on required physical network/decode evidence.
A successful build, listener code, RTP packets, or host pipeline construction
is deliberately not substituted for decoded video.

## Evidence classification

Physically runtime-verified:

- upload and boot of the Phase 02 image from `0x10000`;
- real OV2640/VGA/JPEG camera operation and 601/601 lease equality;
- flat heap, stable stack margin, BLE readiness, bounded startup warning, and
  absence of reset/watchdog/recovery during 123.355 seconds;
- incomplete provisioning and truthful non-start of Wi-Fi/snapshot/RTSP.

Test-verified on the host:

- RTSP parser/method/state and RFC 2435 packetizer behavior;
- malformed input and sender-failure paths;
- secure probe parsing and GStreamer pipeline availability/start/stop.

Build/static-verified only:

- persistent Wi-Fi retry behavior and reconnection state transitions;
- listener restart behavior, socket timeouts, two-client slot accounting, and
  one-client snapshot cap;
- authenticated snapshot/RTSP network handling and all new network metrics;
- PSRAM-copy-before-network-send behavior on hardware.

Not verified:

- any real Got-IP, device IP, snapshot response, RTSP response, RTP packet, or
  independently decoded device frame;
- physical Wi-Fi loss/recovery, RTSP disconnect/reconnect, slow client, two
  concurrent clients, or socket exhaustion;
- BLE/Wi-Fi/RTSP coexistence and the startup warning under radio/network load.

## Remaining risks

1. The external provisioning blocker prevents all network acceptance.
2. Wi-Fi retry/listener recovery and socket/slot cleanup are not yet physically
   exercised despite source/test coverage.
3. The ten-descriptor budget has no spare capacity at two RTSP clients plus one
   snapshot client; physical pressure testing is still mandatory.
4. The BLE-startup-correlated `EV-EOF-OVF`/`NO-SOI` event is contained in the
   current no-network run but remains untested under Wi-Fi/RTSP load.
5. The ignored local `partitions.csv` must be made a deliberate tracked build
   input before final handoff.
6. Python cannot guarantee zeroization of every immutable in-memory copy of the
   prompted key; the probe nevertheless keeps it out of argv, environment,
   URLs, files, and logs and disables core dumps best-effort.

## Exact instructions to resume

The next action is **resume Phase 02**, not start Phase 03.

1. Provision the physical node through the existing authorized BLE/config
   workflow, or supply an approved NVS image, with legitimate Wi-Fi STA
   credentials, gateway metadata, node/room identifiers, snapshot/RTSP ports,
   and a 64-hex camera authentication key. Do not place secrets in source,
   reports, shell history, or chat.
2. Reboot without erasing NVS and record real `Got IP`, actual IPv4, snapshot
   bind, and RTSP listener bind lines. Keep the gateway disconnected for the
   standalone portion.
3. Run the authenticated snapshot probe and require an HTTP 200 `image/jpeg`
   response that an independent decoder fully loads; record dimensions and
   byte count without recording the key:

   ```sh
   python3 tools/snapshot_probe.py \
     --url http://<actual-device-ip>:<actual-snapshot-port>/api/snapshot
   ```
4. Run:

   ```sh
   python3 tools/rtsp_decode_probe.py \
     --url rtsp://<actual-device-ip>:<actual-rtsp-port>/camera \
     --duration 30
   ```

   Enter the key only at the no-echo `/dev/tty` prompt. Require successful
   OPTIONS, DESCRIBE, SETUP, PLAY, at least one post-`jpegdec` RGB frame,
   authenticated keepalive, and TEARDOWN.
5. Repeat after client disconnect/reconnect, network loss/recovery, a slow
   client, and two-client/socket-pressure cases. Record frame/transmit/drop,
   socket/client lifecycle, heap, stack, ownership, and reset/watchdog counters.
6. Monitor `EV-EOF-OVF` and `NO-SOI` specifically after BLE-ready and during
   Wi-Fi/RTSP load. Change no priority or affinity unless new physical evidence
   demonstrates a sustained fault and an A/B test justifies it.
7. Only after every Phase 02 physical/decode criterion passes should this
   report be superseded with a passing result, then read the complete Phase 03
   specification and begin Phase 03.

## 2026-07-16 authoritative completion-status addendum

This addendum supersedes older artifact/runtime summaries where values differ.
Phase 02 remains **incomplete**; Phase 03 has not started.

1. **BLE/Wi-Fi memory root cause:** BLE Mesh leaves insufficient contiguous
   internal/DMA-capable memory for Wi-Fi static RX allocation. Wi-Fi-first
   leaves only about 6 KiB and prevents BT initialization. Clean BLE shutdown
   without memory release leaves about 5.8 KiB minimum and is unsafe; clean
   shutdown plus irreversible `esp_bt_mem_release(ESP_BT_MODE_BTDM)` leaves
   about 56 KiB minimum and sustained camera operation.
2. **Tested startup variants:** camera+BLE baseline; BLE then Wi-Fi; Wi-Fi then
   BLE; clean BLE shutdown without release; shutdown plus BTDM release; and the
   restored normal BLE-bootstrap selected image.
3. **Before/after resources:** BLE/Wi-Fi failure reached 451 bytes minimum
   internal heap; Wi-Fi-first retained about 6 KiB; shutdown-without-release
   about 5.8 KiB; BTDM release about 56 KiB with 4.99 FPS. The final normal
   BLE-bootstrap regression measured 80,755 current/71,463 minimum internal.
4. **Final task/core/priority architecture:** camera and Bluetooth driver
   affinity/priorities are unchanged; camera runtime is unpinned priority 4
   (1,288-byte HWM), BLE configuration worker unpinned priority 5 (4,748-byte
   HWM), and each enabled storage sink owns an independent bounded worker.
5. **State/timers/queues/watchdog:** the coordinator models camera, BLE, Wi-Fi,
   portal, RTSP, storage, reconfigure, and shutdown states with bounded waits,
   timeout and progress counters. SD/web queues are independent depth-two
   queues sharing one reference-counted PSRAM JPEG under a 192 KiB cap. Only
   IDLE0/IDLE1 feed the real five-second task watchdog.
6. **Simultaneous BLE+Wi-Fi:** physically demonstrated unsafe; sustained
   simultaneous production operation is not claimed.
7. **Fallback:** committed configuration triggers validated clean BLE shutdown,
   irreversible BTDM release, then Wi-Fi. Any transition failure boundedly
   reboots into Wi-Fi-exclusive mode. Authenticated one-shot BLE reconfiguration
   deliberately reboots into BLE-exclusive mode with Wi-Fi off.
8. **Local camera without gateway:** physically verified in the final normal
   run: first 11,112-byte VGA JPEG, 151/151 ownership, zero failures, and
   4.90-4.99 FPS; gateway/network services remained inactive.
9. **Storage pipeline:** independent registered SD and web sinks, separate
   depth-two queues/workers and metrics, reference-counted shared PSRAM copy,
   per-sink drop isolation, bounded retention, and zero allocation when disabled.
10. **SD result:** ESP-IDF 5.3.2 pin inspection supports a future one-bit trial
    on CLK14/CMD15/D0=2. Disabled/continuous/periodic/event policy validation,
    retention bounds, safe paths, scheduling, backoff, and NVS loading are
    host/build tested. No pins were assigned and no physical success is claimed
    because card presence and recording policy were not supplied.
11. **Web-upload result:** NVS fields and validation cover URL, authentication
    reference, timeout, interval, enable state, and bounded request/response
    sizes. Credential-bearing URLs and unauthenticated enabled uploads fail
    closed; backoff is host-tested. No transport endpoint or physical success
    is claimed because no real API contract was supplied.
12. **Files changed:** coordinator, frame pipeline/policy, BLE Mesh worker and
    transition API, NVS one-shot boot mode, application boot orchestration,
    authenticated camera-server reboot endpoint, SD/web storage policy and NVS
    loading interfaces, host policy tests, README, secure reboot helper, and
    the three Phase 02 reports.
13. **Build/test/upload:** ESP-IDF 5.3.2 build SUCCESS at 85,324 bytes RAM and
    1,610,900 bytes flash; CTest 1/1 passed; helper compile/lint/help checks and
    diff check passed; upload to `/dev/ttyUSB0` succeeded without touching NVS.
14. **Final firmware SHA-256:** `firmware.bin` is
    `798f224b8df27515ba0a302cc9b78286ad640c35dbf79dc108397798582d78f4`.
15. **Physical runtime:** 33.203-second final normal regression, 151/151 frames,
    zero ownership/release/recovery failure, 4.90-4.99 FPS, internal minimum
    71,463 bytes, zero pipeline copies/drops, two startup-only NO-SOI, and no
    EV-EOF-OVF, reset, watchdog, panic, or public capture failure.
16. **Verified/unverified:** normal local BLE-bootstrap camera runtime is
    physical; policy, transition, and one-shot endpoint are build/test/static.
    Real transition invocation, Got-IP, snapshot/RTSP decode, reconnect/pressure,
    SD write, and web upload remain physically unverified.
17. **Remaining limitations:** legitimate provisioning/network values, microSD
    presence plus recording policy, and a real upload API contract are still
    required. Continuous BLE after Wi-Fi is intentionally unsupported. Phase
    02 cannot pass until the required network/decode and applicable storage
    evidence is obtained.
