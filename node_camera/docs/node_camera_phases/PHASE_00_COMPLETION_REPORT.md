# Phase 00 Completion Report

## Result

Phase 00 is complete. The current firmware was audited, host-tested, built,
physically uploaded through `/dev/ttyUSB0`, booted under serial monitoring, and
observed after startup. No firmware source was changed, so the recorded runtime
is a clean baseline of the code that existed at the start of this phase.

The hardware baseline is mixed:

- The physical ESP32 and OV2640 are detected, and the camera driver initializes
  VGA/JPEG capture with two PSRAM framebuffers.
- A valid physical JPEG framebuffer is not yet verified because the
  unprovisioned boot path never calls `camera_capture_acquire()`.
- The device has no complete NVS provisioning record.
- The BLE Mesh recovery path is broken by an invalid model composition, so the
  device cannot currently provision itself and cannot reach Wi-Fi, snapshot, or
  RTSP startup.
- The camera driver emitted real `NO-SOI` and `EV-EOF-OVF` warnings during
  BLE startup. The EOF line is a confirmed driver event-queue overflow; its
  scheduling cause is not yet proven.
- After startup, 60 further seconds produced no panic, reset, or task-watchdog
  message. This short idle window is not a stability test.

Detailed raw evidence and the full subsystem audit are in
`watch_dog/RUNTIME_DEBUG_REPORT.md`.

## Tasks completed

- Read `PHASE_00_AUDIT_AND_BASELINE.md` completely before repository work.
- Read the current instructions, phase set, existing docs, test docs, version
  metadata, previous verification note, and repository-local constraints.
- Inspected Git status, diff, log, prior node-camera commit, tracked files, and
  pre-existing untracked phase files.
- Confirmed there was no prior `watch_dog/` report and did not repeat the
  July 3 source-only implementation work described in `docs/README.md`.
- Queried the existing `.codegraph/` index before raw source discovery and
  used both code graphs to trace the main/camera/network/server paths.
- Inspected all application C sources and public headers.
- Inspected the relevant vendored camera init, task, queue, framebuffer-get, and
  framebuffer-return implementation.
- Inspected PlatformIO, CMake, ESP-IDF, partition, dependency, sdkconfig, HTTP
  server, FreeRTOS, task-priority, BLE Mesh API, and generated build settings.
- Audited camera capture, real model/pins, Wi-Fi, BLE Mesh/provisioning, NVS,
  gateway dependency, HTTP snapshot, RTSP/RTP, tasks/cores, watchdog, timers,
  heap controls, queues, framebuffer ownership, sockets, reconnects, reset
  paths, tests, build configuration, and upload offsets.
- Ran the complete available host test suite: 1/1 passed.
- Performed a clean PlatformIO firmware build with the installed ESP-IDF.
- Uploaded bootloader, partition table, OTA data, and firmware to the physical
  ESP32-CAM on `/dev/ttyUSB0`; every esptool write passed hash verification.
- Captured a fresh normal boot and application log at 115200 baud.
- Kept the monitor attached for a further 60 seconds after `app_main()`
  returned.
- Created the required runtime debug report and both required completion-report
  paths.
- Did not inspect or modify `node_sensor_enviroment` or
  `node_rfid_finger_print`.

## Current architecture and runtime flow

```text
app_main (CPU0)
  -> initialize NVS and attempt complete nine-field config load
  -> initialize AI-Thinker/OV2640 camera independently of NVS/network
  -> if config is complete:
       initialize Wi-Fi STA on core 0
       create unpinned server-start task
       -> wait without a deadline for Got-IP
       -> start authenticated HTTP snapshot server
       -> create RTSP TCP listener
          -> max two per-client RTSP tasks
          -> acquire real camera framebuffer
          -> RFC 2435 JPEG/RTP packetization
          -> UDP unicast RTP
          -> return the same camera framebuffer
  -> if config is incomplete:
       initialize BLE Mesh provisioning on core 0
       -> current composition fails
       -> no Wi-Fi, HTTP, or RTSP startup
```

There is no cloud client and no runtime connection to `gateway_ip` or
`gateway_port`. Those fields are nevertheless mandatory for NVS validation,
so gateway configuration is a startup gate. Gateway reachability is not checked
after a valid record exists.

## Camera capture audit

Source of truth for the pin map is `src/camera_capture.c`:

```text
AI-Thinker ESP32-CAM
PWDN=32 RESET=-1 XCLK=0 SIOD=26 SIOC=27
D7=35 D6=34 D5=39 D4=36 D3=21 D2=19 D1=18 D0=5
VSYNC=25 HREF=23 PCLK=22
```

Configuration is 20 MHz XCLK, JPEG, VGA/quality 12/two PSRAM framebuffers when
PSRAM exists, otherwise QVGA/quality 16/one DRAM framebuffer. The physical
sensor identified itself as OV2640 (PID `0x26`) at SCCB address `0x30`.

Framebuffer ownership is source-correct in the two current consumers:

- `camera_capture_acquire()` takes the serialization mutex and obtains a real
  driver framebuffer with a driver-side 4-second maximum wait.
- Invalid frames are returned before the acquire call fails.
- Snapshot releases after `httpd_resp_send()`.
- RTSP releases after packetization on both success and error.
- `camera_capture_release()` returns the exact driver pointer and releases the
  mutex.

No missing return was found. The mutex is held during HTTP transmission and all
RTP sends, so a slow client delays other capture users. Five consecutive
driver-frame failures permanently clear camera readiness until reboot; there is
no reinit/backoff.

The physical boot verified camera initialization, not a valid acquired JPEG.
It also produced:

```text
cam_hal: NO-SOI - JPEG start marker not at pos 0
cam_hal: EV-EOF-OVF
cam_hal: NO-SOI - JPEG start marker missing
```

`EV-EOF-OVF` is emitted when the ISR cannot enqueue an EOF event because the
camera event queue is full. BLE startup happened in the same interval, but
causation is unverified.

## Wi-Fi, BLE Mesh, provisioning, and reconnect audit

NVS validation requires SSID, 8-63 byte password, gateway IPv4/port, node ID,
room ID, distinct nonzero snapshot/RTSP ports, a 64-hex auth key, and the
provisioned flag. The real device took the incomplete-record path.

BLE Mesh failure is physically verified:

```text
BLE_MESH: Configuration Client only allowed in primary element
BLE_MESH: Failed to set mesh/role data (err 4359)
BLE_MESH: Invalid adv queue
```

Root cause: `src/ble_mesh_handler.c` places the Configuration Client model in
the second element. The installed ESP-IDF 5.3.2 implementation explicitly
rejects that model outside the primary element. The Configuration Client is
unused elsewhere. The application also ignores callback registration and
`esp_ble_mesh_node_prov_enable()` return values and unconditionally logs that
Mesh/provisioning is ready.

The Wi-Fi path was source-audited but not run because no credentials were
available and none were fabricated. Reconnect delay is bounded from 1 to 60
seconds, but the one-shot retry task has a race: a disconnect event arriving
before `s_retry_task` is cleared can be dropped, leaving no next retry. The
server-start task waits indefinitely for the first IP. Services have no explicit
stop/restart path after an IP change.

## RTSP, HTTP, sockets, and server audit

Host tests pass for RTSP request parsing/rejection, SDP identity fields,
constant-time authorization comparison, timeouts, malformed JPEG rejection,
provisioning bounds, and RFC 2435 JPEG/RTP fragmentation, offsets, sequence,
timestamp, and marker behavior.

The physical device never started Wi-Fi, so no HTTP or RTSP runtime claim is
made.

Source findings:

- Snapshot is authenticated and returns only a real acquired JPEG; unavailable
  capture/Wi-Fi returns 503 and bad auth returns 401.
- RTSP supports OPTIONS, authenticated DESCRIBE/SETUP/PLAY/TEARDOWN, UDP
  unicast, static payload type 26, and at most two client tasks.
- RTP/RTCP UDP pairs are bounded to ports 6970-7070 and cleaned up on the
  inspected failure paths.
- Session TCP/UDP sockets, heap allocation, and client slots are released on
  normal teardown and inspected task-error paths.
- RTCP sockets are reserved but no sender reports are implemented.
- RTSP control sends have no send timeout.
- Snapshot holds the framebuffer/mutex across the HTTP server's five-second
  send timeout.
- A playing RTSP session refreshes activity on sent frames rather than client
  input, so a stale client with an open TCP control connection may retain a
  slot.
- A non-`EINTR` listener accept error ends the listener permanently.
- Bind/listen failure occurs asynchronously after `camera_server_start()`
  returns and has no restart path.
- Effective lwIP maximum sockets is 10. A full two-client RTSP server uses
  seven descriptors before HTTP server/client descriptors, creating a real
  descriptor-exhaustion risk under concurrency.

## Tasks, cores, watchdog, timers, heap, and reset audit

Effective runtime is 160 MHz even though `sdkconfig.defaults` requests 240 MHz;
the tracked effective `sdkconfig.esp32cam` selects 160 MHz, which the physical
boot confirmed. This configuration drift must be resolved intentionally.

Important task placement:

| Task | Priority | Stack | Affinity |
|---|---:|---:|---|
| main | 1 | 8192 | core 0 |
| camera driver | 23 | 4096 | core 0 |
| BT controller | 23 | installed default | core 0 |
| BTU / BTC | 20 / 19 | 4352 / 3072 | core 0 |
| Wi-Fi driver | installed default | installed default | core 0 |
| server-start | 5 | 4096 | unpinned |
| HTTP server | 5 | 4096 | unpinned |
| RTSP listener | 5 | 6144 | unpinned |
| each RTSP client | 5 | 10240 | unpinned |
| Wi-Fi retry | 4 | 2048 | unpinned |
| FreeRTOS timer service | 1 | 2048 | unpinned |

BLE and Wi-Fi are mutually exclusive branches today, but each competes with the
camera on core 0. The vendored camera driver does not check whether its
`xTaskCreatePinnedToCore()` succeeded.

ESP-IDF's task watchdog is enabled, auto-initialized at five seconds, monitors
both idle tasks, and is configured not to panic. No application task is
explicitly registered/fed. No application software timer is created;
`esp_timer_get_time()` is only used for monotonic capture/RTSP timestamps, and
delays/backoff use `vTaskDelay()`.

The physical PSRAM device is 8 MB with 4 MB mapped. Capture refuses to start
below 24 KiB free internal heap. There are no runtime free/minimum-heap,
stack-high-water, queue-depth, frame-count, or FPS diagnostics, so memory trend,
stack margin, and leaks remain unverified.

The observed reset was the intentional monitor reset and was reported as
`POWERON_RESET`. No panic, reset loop, or watchdog output occurred during the
additional 60-second idle observation.

## Files inspected

Governing/docs/history:

- `CLAUDE.md`
- `docs/README.md`, `test/README.md`, `include/README`, `lib/README`
- all six files under `docs/node_camera_phases/`
- `third_party/README.md`
- Git status/diff/log and the prior local-first `src/main.c` commit
- `.codegraph/daemon.log` and the indexed code graph

Application/build/test:

- `src/main.c`
- `src/camera_capture.c`, `src/camera_server.c`,
  `src/camera_protocol.c`
- `src/wifi_manager.c`, `src/ble_mesh_handler.c`,
  `src/nvs_config.c`, `src/provisioning_parser.c`
- all corresponding headers under `include/`
- `test/test_camera_protocol.c`, `test/CMakeLists.txt`, and the fresh CTest log
- `platformio.ini`, `partitions.csv`, `sdkconfig.defaults`,
  `sdkconfig.esp32cam`, `dependencies.lock`, root/src CMake files
- generated `sdkconfig.h`, firmware/partition images, image metadata, and sizes

Relevant installed/vendored implementation:

- camera `esp_camera_init/fb_get/fb_return`, `cam_config`, `cam_task`,
  `cam_take`, `cam_give`, queue/ISR code, and camera headers/Kconfig
- ESP-IDF 5.3.2 HTTP server defaults
- ESP-IDF 5.3.2 BLE Mesh init/provisioning/model APIs and primary-element check
- ESP-IDF 5.3.2 FreeRTOS/task priority and core-affinity definitions

## Files changed

Only reports were added:

- `watch_dog/RUNTIME_DEBUG_REPORT.md`
- `watch_dog/PHASE_00_COMPLETION_REPORT.md`
- `docs/node_camera_phases/PHASE_00_COMPLETION_REPORT.md`

No C source, header, build configuration, third-party source, or file in another
node was modified.

## Exact test/build/upload/runtime evidence

Commands:

```sh
cmake -S test -B test/build
cmake --build test/build --clean-first
ctest --test-dir test/build --output-on-failure
pio run -e esp32cam -t clean
pio run -e esp32cam -v
pio run -e esp32cam -t upload --upload-port /dev/ttyUSB0
pio device monitor --port /dev/ttyUSB0 --baud 115200
```

Results:

```text
Host tests: 1/1 passed, 0 failed
PlatformIO: SUCCESS
RAM:   83260 / 327680 bytes (25.4%)
Flash: 1562116 / 2031616 bytes (76.9%)
firmware.bin: 1562480 bytes
firmware.bin SHA-256:
8685055b57a2376501353e7ab651bc9ac23895043dadec6760448e6fdd27bb87

Physical chip: ESP32-D0WDQ6-V3 revision 3.0
Physical flash: 4MB
Bootloader write: 0x1000, hash verified
Partition write:  0x8000, hash verified
OTA data write:   0xD000, hash verified
Application write: 0x10000, hash verified
Physical boot: Loaded app from partition at offset 0x10000
Physical sensor: Detected OV2640 camera, PID=0x26, SCCB address=0x30
Physical buffers: two 61440-byte framebuffers in PSRAM
Physical NVS branch: no complete provisioning record
Physical BLE result: invalid composition / mesh role error 4359 / invalid adv queue
Additional idle monitor: 60 seconds, no new output, panic, reset, or WDT line
```

PlatformIO printed a non-fatal failed attempt to install
`PyYAML>=6.0.2` into Debian's externally managed system Python. The same
commands continued to PlatformIO `SUCCESS`, and the produced image was
physically uploaded and booted. This remains a toolchain reproducibility issue.

## Root causes found

1. **BLE Mesh provisioning is broken.** The unused Configuration Client model is
   in the second element; installed ESP-IDF permits it only in the primary
   element. Mesh internals fail and the advertising queue is never created.
2. **BLE readiness logging is false-positive.** Required return values are
   ignored and a success line is emitted even after the stack reports failure.
3. **Standalone service startup is gated by a full gateway-era record.** Wi-Fi
   and servers start only when all nine NVS fields, including otherwise-unused
   gateway address/port, are valid. On the real unprovisioned device there is no
   capture consumer, Wi-Fi, snapshot, or RTSP.
4. **Actual capture is not exercised in the unprovisioned path.** Camera init
   alone cannot prove framebuffer validity; this is why Phase 00 cannot claim
   real image capture.
5. **Camera EOF event queue overflow occurred physically.** The driver confirmed
   its ISR could not enqueue an EOF event. Whether the cause is BLE/core-0
   contention, sensor startup/desynchronization, or another timing fault remains
   unproven.
6. **Effective clock configuration conflicts with defaults.**
   `sdkconfig.defaults` asks for 240 MHz while the effective tracked config and
   runtime are 160 MHz.
7. **Wi-Fi retry can lose a disconnect.** The one-shot retry handle is cleared
   after reconnect is attempted, allowing an intervening disconnect event to be
   ignored without scheduling another attempt.
8. **Server recovery and socket bounds are incomplete.** RTSP listener failures
   are terminal, control sends are unbounded, and the ten-socket system limit is
   tight for two RTSP clients plus HTTP.

## Remaining risks and issues

- No real JPEG frame acquired/released.
- BLE provisioning unusable.
- No Wi-Fi, snapshot, or RTSP hardware runtime.
- No RTSP decode result.
- No heap trend, minimum heap, stack high-water, FPS, frame/drop counters, or
  queue telemetry.
- Camera driver task creation return is unchecked.
- Five driver failures disable capture until reboot.
- Camera mutex/framebuffer is held during network sends.
- No bounded server-start deadline or listener restart.
- Playing RTSP clients can retain slots without real client activity.
- RTCP sender reports are absent.
- Possible lwIP socket exhaustion at maximum clients.
- No long-run, reconnect, slow-client, or BLE/camera coexistence test.
- PlatformIO's attempted system-Python PyYAML upgrade is not reproducible-clean.
- Camera driver version metadata differs between `third_party/README.md` and
  `library.json`.

## Verified versus unverified

Verified by physical hardware:

- successful flash and hash verification at the actual offsets;
- application boot from `0x10000`;
- ESP-IDF version, 4 MB flash, PSRAM presence/mapping, dual-core chip;
- OV2640 identity and camera-driver initialization;
- actual no-provisioning branch;
- actual BLE Mesh failure;
- actual camera SOI/EOF queue warnings;
- no panic/reset/WDT message in the short idle window.

Verified by source/build/host test only:

- exact AI-Thinker pins and configured frame settings;
- current framebuffer-return paths;
- bounded provisioning parser and auth comparison;
- RTSP parser, SDP, timeout helper, and RFC 2435 packetizer unit behavior;
- compilation against installed ESP-IDF 5.3.2.

Unverified:

- valid physical JPEG capture and sustained capture;
- HTTP snapshot response;
- physical RTSP negotiation/transmission/decoding;
- Wi-Fi connect/reconnect and gateway-disconnected behavior;
- working BLE provisioning and NVS commit;
- long-run heap, task, watchdog, queue, socket, and framebuffer stability.

## Exact instructions for Phase 01

1. Read `watch_dog/PHASE_00_COMPLETION_REPORT.md` and
   `watch_dog/RUNTIME_DEBUG_REPORT.md` first. Do not repeat the Phase 00 graph,
   pin-map, toolchain, partition, or source-only protocol audit.
2. Continue from the exact current tree and keep all work inside
   `node_camera`.
3. Fix BLE Mesh composition before relying on provisioning. Because the
   Configuration Client is unused, remove it and the second element unless a
   demonstrated requirement exists; otherwise place it in the primary element
   as required by installed ESP-IDF 5.3.2.
4. Check and log every return from provisioning callback registration, custom
   model callback registration, `esp_ble_mesh_init()`, and
   `esp_ble_mesh_node_prov_enable()`. Do not print ready/enabled until the
   corresponding operation actually succeeds.
5. Add a bounded local capture diagnostic/runtime task that starts after camera
   init regardless of NVS, Wi-Fi, gateway, or BLE status. Use only the existing
   real `camera_capture_acquire/release` API. Return every acquired framebuffer
   exactly once on every path.
6. On the first real frame and at a bounded periodic interval, log real
   width/height/byte length, capture success/failure/drop counters, free and
   minimum heap, task core, and stack high-water mark using APIs present in the
   installed ESP-IDF 5.3.2. Do not log or synthesize image contents.
7. Establish with separate physical trials whether the camera captures valid
   JPEGs before BLE init, during/after corrected BLE init, and with BLE disabled.
   Use those results before changing task priority or affinity. Specifically
   determine why `NO-SOI` and `EV-EOF-OVF` appeared.
8. Add bounded camera retry/reinitialization/backoff only for observed failures;
   do not leave the current reboot-only five-failure terminal state as the only
   recovery.
9. Keep local capture independent of network state. Do not expose an
   unauthenticated endpoint and do not hardcode Wi-Fi credentials or auth keys.
   Separate local camera readiness from the currently over-coupled
   gateway/config validation.
10. Resolve the 240 MHz default versus 160 MHz effective-config conflict
    intentionally and record the chosen physical-runtime value; do not change it
    solely on assumption.
11. Correct the Wi-Fi retry lost-event race and make connection/server retries
    bounded and observable. Do not perform blocking work in Wi-Fi or BLE
    callbacks.
12. Build and run host tests, upload through `/dev/ttyUSB0`, capture a fresh
    normal boot, and prove multiple valid real frames are acquired and released
    while gateway and Wi-Fi are absent. Record real heap/counter evidence and
    verify no panic/reset/watchdog loop.
13. Write `watch_dog/PHASE_01_COMPLETION_REPORT.md`. Stop before Phase 02.

Phase 00 stops here. No Phase 01 implementation was started.

