# Node Camera Runtime Debug Report


## 2026-07-17T02:58:33+07:00 — Phase 02 Architecture A physical result

- Scope stayed inside node-camera; Phase 03 was not started and `/dev/ttyUSB1`
  was never accessed.
- Final normal boot skipped BLE initialization, released inactive BTDM memory
  before Wi-Fi, obtained `192.168.16.120`, then started HTTP, RTSP, one-bit SD,
  and diagnostics in that order. Internal heap was 133,083 bytes before
  release, 201,283 after release, 70,939 after Wi-Fi init (minimum 68,903), and
  about 50.9 KiB after all services (observed minimum 40,443).
- The physical SD failure was isolated to `fdopen()` returning `ENOSYS`.
  Descriptor `write` + `fsync` + `close` replaced that unsupported bridge.
  Four scheduled writes/readbacks then passed 4/4 with zero write-stage
  failures; format counters remained 0/0/0 and `auto_format=0`.
- Capture ownership remained balanced at 198 acquired / 198 returned / zero
  outstanding / zero release errors; watchdog errors, task-creation failures,
  queue leaks, panic, and reset loops were not observed.
- Final Pillow probes decoded a 9,113-byte live VGA JPEG and a 9,092-byte
  verified SD readback as 640x480 RGB. The required 30-second authenticated
  RTSP sequence decoded 215 RGB frames at 7.153 FPS, completed five keepalives
  and TEARDOWN, and reported zero GStreamer warnings/errors.
- One earlier live HTTP probe ended before its declared body length; an
  immediate retry and the final post-reset live probe passed. The transient is
  retained as a residual reliability observation.
- Final artifacts: `firmware.bin` 1,681,824 bytes SHA-256
  `40aa5017b37843e755f9bf11361af10face38887170331cce5aecfa79dc37126`;
  `firmware.elf` 15,370,924 bytes SHA-256
  `ac2588b4fde423be5f3ed9a44be90b0e3ac1a54b14f2e639fce634f2009f2ef4`.
  Upload succeeded to the verified CH340 `/dev/ttyUSB0` without NVS erase;
  boot confirmed NVS `0x9000`, app `0x10000`, and ELF prefix `ac2588b4f`.
- The 64 GB card was never formatted. The once-per-boot format mechanism is
  host/build verified only, pending explicit erase authorization.


## Phase 00 baseline

- Evidence date: 2026-07-15 (Asia/Ho_Chi_Minh, UTC+07:00)
- Repository scope: `/home/huynn/smart_home/node_camera` only
- Physical serial device: `/dev/ttyUSB0`
- Git HEAD at final evidence collection: `1376dfa1696a99903be82ba61b943bff1ee23631`
- Firmware source changes made in Phase 00: none
- Prior `watch_dog/` reports: none; the directory did not exist before this phase

This is a baseline report. It distinguishes source/build observations from facts
seen on the physical ESP32-CAM. It does not treat camera detection as proof that
a valid JPEG frame was acquired, and it does not treat protocol unit tests as
proof that RTSP video was transmitted or decoded.

## Toolchain and source of truth

- PlatformIO Core: `6.1.19`
- Installed PlatformIO platform: `espressif32 53.3.11`
- Installed ESP-IDF framework: `3.50302.0`, reporting ESP-IDF `5.3.2.241224`
- Upload tool: esptool.py `4.8.5`
- Target: PlatformIO board `esp32cam`, ESP-IDF framework, 4 MB flash
- Camera component: vendored Espressif `esp32-camera`; `third_party/README.md`
  identifies v2.1.7 commit `202df95d7b1dc72e9303ad78f47b8dc9f339e6a1`.
  `third_party/esp32-camera/library.json` still says `2.0.0`, so the README and
  library metadata are not consistent.
- Managed component: `espressif/esp_jpeg 1.3.1`

The installed ESP-IDF headers and implementation were inspected for the APIs
used by the firmware. In particular, the HTTP server defaults, BLE Mesh API
return types/behavior, FreeRTOS priority definitions, and ESP task priorities
all come from the installed ESP-IDF 5.3.2 tree. No newer-IDF API is assumed.

## Exact build and test evidence

Host test command:

```sh
cmake -S test -B test/build
cmake --build test/build --clean-first
ctest --test-dir test/build --output-on-failure
```

Result at 2026-07-15 23:10 +07:00:

```text
1/1 Test #1: camera_protocol_tests ............ Passed 0.00 sec
100% tests passed, 0 tests failed out of 1
camera protocol safety tests passed
```

Clean firmware build commands:

```sh
pio run -e esp32cam -t clean
pio run -e esp32cam -v
```

Result:

```text
PLATFORM: Espressif 32 (53.3.11)
framework-espidf @ 3.50302.0 (5.3.2)
RAM:   25.4% (used 83260 bytes from 327680 bytes)
Flash: 76.9% (used 1562116 bytes from 2031616 bytes)
========================= [SUCCESS] Took 4.15 seconds =========================
```

Build artifact evidence:

```text
firmware.bin    1562480 bytes
firmware.elf   14451340 bytes
bootloader.bin    26992 bytes
partitions.bin     3072 bytes
firmware.bin SHA-256:
8685055b57a2376501353e7ab651bc9ac23895043dadec6760448e6fdd27bb87
esptool image checksum: valid
esptool validation hash: 76bf11a864abda0dfde56b2c34cc2d2ff55ddfc50b4733caa9c4689bc8932969 (valid)
```

PlatformIO also attempted to upgrade `PyYAML>=6.0.2` through `/usr/bin/python3`
and printed Debian's `externally-managed-environment` error. The command
continued and ended in PlatformIO `SUCCESS`; compilation, size calculation,
upload, and runtime all proceeded. This is a real reproducibility warning, not
a firmware-build failure in this run.

## Exact upload and partition evidence

Command:

```sh
pio run -e esp32cam -t upload --upload-port /dev/ttyUSB0
```

Physical device identified by esptool:

```text
Chip is ESP32-D0WDQ6-V3 (revision v3.0)
Features: WiFi, BT, Dual Core, 240MHz
Crystal is 40MHz
Auto-detected Flash size: 4MB
```

All written images passed esptool hash verification. Actual write offsets were:

```text
0x00001000: 26992-byte bootloader
0x00008000: 3072-byte partition table
0x0000d000: 8192-byte OTA data image
0x00010000: 1562480-byte application image
Leaving...
Hard resetting via RTS pin...
```

Decoded build partition table and physical boot log agree:

```text
nvs      data/nvs  0x00009000  16K
otadata  data/ota  0x0000d000   8K
phy_init data/phy  0x0000f000   4K
ota_0    app/ota_0 0x00010000 1984K (0x001f0000)
ota_1    app/ota_1 0x00200000 1984K (0x001f0000)
boot: Loaded app from partition at offset 0x10000
```

The normal firmware upload did not erase or write the NVS partition at
`0x9000`; the runtime therefore reflects the configuration already present on
the device.

## Exact physical boot/runtime evidence

Serial settings: `/dev/ttyUSB0`, 115200 baud, 8-N-1. The first manual monitor
reset left DTR active and correctly produced `DOWNLOAD_BOOT` / `waiting for
download`. DTR was then made inactive and RTS was toggled, producing a normal
`SPI_FAST_FLASH_BOOT`. This reset was the start of the recorded runtime window.

Verified physical boot lines:

```text
rst:0x1 (POWERON_RESET),boot:0x13 (SPI_FAST_FLASH_BOOT)
boot: ESP-IDF 5.3.2.241224 2nd stage bootloader
boot.esp32: SPI Flash Size : 4MB
boot: Loaded app from partition at offset 0x10000
esp_psram: Found 8MB PSRAM device
esp_psram: PSRAM initialized, cache is in low/high (2-core) mode.
esp_psram: Virtual address not enough for PSRAM, map as much as we can. 4MB is mapped
cpu_start: cpu freq: 160000000 Hz
app_init: Project name: node_camera
app_init: App version: 1376dfa-dirty
app_init: ESP-IDF: 5.3.2.241224
main_task: Started on CPU0
```

Verified physical camera lines:

```text
NODE_CAMERA_MAIN: Initializing local-first camera node
cam_hal: cam init ok
sccb: pin_sda 26 pin_scl 27
camera: Camera PID=0x26 VER=0x42 MIDL=0x7f MIDH=0xa2
camera: Detected OV2640 camera
camera: Detected camera at address=0x30
cam_hal: PSRAM DMA mode disabled
cam_hal: Allocating 61440 Byte frame buffer in PSRAM
cam_hal: Allocating 61440 Byte frame buffer in PSRAM
cam_hal: cam config ok
CAMERA_CAPTURE: Camera initialized: AI-Thinker pins, VGA/PSRAM, JPEG quality 12, 2 framebuffer(s)
cam_hal: NO-SOI - JPEG start marker not at pos 0
cam_hal: EV-EOF-OVF
cam_hal: NO-SOI - JPEG start marker missing
```

The first group proves SCCB communication, OV2640 identity, camera-driver
initialization, VGA/JPEG configuration, and allocation of both driver buffers.
It does not prove a valid JPEG framebuffer. The application never called
`camera_capture_acquire()` on this unprovisioned boot, and the driver emitted
SOI/desynchronization warnings plus an EOF event-queue overflow.

Verified provisioning/BLE lines:

```text
NODE_CAMERA_MAIN: No complete provisioning record; enabling BLE Mesh provisioning, local capture continues
BTDM_INIT: Bluetooth MAC: c8:c9:a3:fa:4d:fe
BLE_MESH: Configuration Client only allowed in primary element
BLE_MESH: Failed to set mesh/role data (err 4359)
BLE_MESH_HANDLER: BLE Mesh initialized and provisioning enabled.
BT_APPL: BTA got unregistered event id 32
BLE_MESH: Invalid adv queue
BLE_MESH_HANDLER: Provisioning enabled. BLE Mesh Device UUID:
dd dd 00 00 00 00 00 00 00 00 c8 c9 a3 fa 4d fe
main_task: Returned from app_main()
```

The application success message is contradicted by the BLE Mesh stack errors.
Provisioning was not considered operational. No Wi-Fi `Got IP`, snapshot-ready,
or RTSP-listening message appeared.

After `app_main()` returned, the serial monitor remained attached for a further
60 seconds. There was no additional output: no panic, reboot, reset loop, or
task-watchdog message was observed. This short idle observation does not verify
long-run stability, heap trend, capture continuity, Wi-Fi reconnect, or active
client behavior.

## Camera model, pins, format, and buffer lifecycle

Source declares the AI-Thinker ESP32-CAM pin map in `src/camera_capture.c`:

```text
PWDN=32 RESET=-1 XCLK=0 SIOD=26 SIOC=27
D7=35 D6=34 D5=39 D4=36 D3=21 D2=19 D1=18 D0=5
VSYNC=25 HREF=23 PCLK=22
```

Configured capture is 20 MHz XCLK, JPEG, VGA, quality 12, two PSRAM buffers,
`CAMERA_GRAB_LATEST` when PSRAM exists. The physical log independently verified
the sensor as OV2640 and confirmed two 61,440-byte PSRAM buffers.

Source ownership trace:

1. `camera_capture_acquire()` takes a mutex for up to 2 seconds.
2. It waits in the vendored `esp_camera_fb_get()`/`cam_take()` for at most
   4 seconds.
3. Null, invalid, oversized, non-JPEG, missing-SOI, or missing-EOI frames are not
   exposed. Invalid driver frames are returned internally before failure.
4. A successful caller receives the driver pointer in `frame.driver_frame`.
5. `snapshot_get_handler()` releases after `httpd_resp_send()` on every
   successful acquire path.
6. `stream_one_frame()` releases after RTP packetization on both packetization
   success and failure.
7. `camera_capture_release()` returns the exact driver buffer, clears the public
   frame, and releases the mutex.

No source-level missing return was found in the two current callers. The mutex
is intentionally held across HTTP transmission or RTP packetization, however,
so a slow network operation delays all other capture users. The physical path
did not exercise either caller.

After five consecutive null/invalid driver frames, `s_ready` becomes false and
capture is disabled until reboot. The driver is not deinitialized or retried.
Low-memory and mutex-timeout failures do not count toward that limit.

## Provisioning, Wi-Fi, gateway, and standalone flow

Current boot flow is:

```text
app_main
  -> NVS init/load
  -> camera init (always attempted first)
  -> valid nine-field NVS record:
       Wi-Fi STA init/connect
       -> detached server-start task waits indefinitely for Got-IP
       -> HTTP snapshot + RTSP listener start once
  -> no valid NVS record:
       BLE Mesh provisioning init
       -> no Wi-Fi and no HTTP/RTSP server
```

The NVS record is only accepted if Wi-Fi SSID/password, gateway IPv4/port,
node/room identity, snapshot/RTSP ports, a 64-hex authentication key, and the
provisioned flag are all valid. Thus gateway fields are a configuration gate
even though `gateway_ip` and `gateway_port` are not used by any runtime socket or
server code after validation. Gateway reachability itself is never checked and
there is no cloud client in this firmware.

Consequences of the physical device's current empty/incomplete record:

- Physical camera initialization occurs without gateway, Wi-Fi, or provisioning.
- No application capture is requested, so real-frame success is unknown.
- No local Wi-Fi interface or SoftAP starts.
- Snapshot and RTSP services cannot start.
- The intended BLE provisioning recovery path fails because of the invalid Mesh
  composition.

The confirmed BLE root cause is in `src/ble_mesh_handler.c`: the Configuration
Client model is placed in `elements[1]`, but the installed ESP-IDF 5.3.2 Mesh
implementation rejects a Configuration Client outside the primary element with
`-EINVAL`. The resulting Mesh setup failure leaves the advertising queue null.
The file also ignores return values from both callback-registration calls and
`esp_ble_mesh_node_prov_enable()`, then emits an unconditional success message.
The Configuration Client is otherwise unused by this camera node.

## FreeRTOS, cores, watchdog, timers, heap, and queues

Effective configuration and source inspection:

| Task/path | Priority | Stack | Core/affinity | Notes |
|---|---:|---:|---|---|
| ESP-IDF main task | 1 | 8192 | core 0 | returns after startup |
| camera driver `cam_task` | 23 (`25-2`) | 4096 | core 0 | driver does not check task-create result |
| BT controller | 23 (`25-2`) | installed default | core 0 | only on unprovisioned branch |
| BTU | 20 (`25-5`) | 4352 | core 0 | Bluedroid |
| BTC | 19 (`25-6`) | 3072 | core 0 | provisioning callback runs here |
| Wi-Fi driver | installed default | installed default | core 0 | only on provisioned branch |
| server-start task | 5 | 4096 | unpinned | waits 2 seconds repeatedly for Wi-Fi |
| HTTP server | 5 | 4096 | unpinned | default send/receive wait is 5 seconds |
| RTSP listener | 5 | 6144 | unpinned | blocking `accept()` |
| each RTSP client (max 2) | 5 | 10240 | unpinned | 40 ms receive timeout, 5 ms loop delay |
| Wi-Fi retry | 4 | 2048 | unpinned | one-shot exponential delay 1-60 seconds |
| FreeRTOS timer service | 1 | 2048 | unpinned | no app software timers are created |

Camera, main, Wi-Fi, BT controller, BTU, and BTC are all configured on core 0
for their respective boot branches. The physical `EV-EOF-OVF` line proves the
camera ISR could not enqueue an EOF event because its driver event queue was
full. BLE startup occurred in the same interval, but the evidence does not yet
prove whether core-0 contention caused the overflow; that remains a Phase 01
hypothesis to test before changing affinity or priorities.

Task watchdog configuration is enabled and auto-initialized at 5 seconds for
both idle tasks. Panic-on-timeout is disabled. Application tasks are not
explicitly subscribed or fed, and there is no application call to
`esp_task_wdt_*`. No watchdog event was seen in the short physical window.

The only app use of `esp_timer` is `esp_timer_get_time()` for monotonic capture
and RTSP timestamps. There are no application `esp_timer_create()` or FreeRTOS
software-timer calls. Retry and scheduling are implemented with `vTaskDelay()`.

PSRAM was physically detected (8 MB device, 4 MB mapped). There is a 24 KiB
internal-heap floor before capture, but the app records neither current nor
minimum heap, stack high-water marks, queue depth, nor frame counts. Heap trend
and leak behavior are therefore unverified.

## Socket and reconnect audit

- Effective `CONFIG_LWIP_MAX_SOCKETS` is 10.
- At two RTSP clients, RTSP alone can own one TCP listener, two TCP control
  sockets, two RTP UDP sockets, and two RTCP UDP sockets: seven descriptors.
  HTTP server control/listener/client descriptors share the same ten-descriptor
  global budget. Exhaustion under concurrent HTTP/RTSP use is a material risk.
- RTP/RTCP port pairs are bounded to 6970-7070. Pair allocation closes both
  descriptors on every inspected failure path.
- Per-session teardown closes RTP, RTCP, and control sockets, frees the session,
  and releases the client slot. Task-create and capacity rejection paths also
  close/free their resources.
- RTSP control `send_all()` has no send timeout and treats any short error,
  including an interrupt, as fatal. A client task can block indefinitely in a
  control response.
- RTP UDP sends have a 200 ms socket send timeout. Frame ownership is retained
  during all packet sends.
- Snapshot sending uses the installed HTTP server's 5-second send timeout while
  retaining the camera mutex/framebuffer.
- Playing sessions refresh activity on every transmitted frame, not on client
  activity. A client whose TCP connection remains open can retain a slot even if
  it no longer receives RTP.
- The RTSP listener has no restart/backoff. A non-`EINTR` accept error ends it
  permanently. An asynchronous bind/listen failure is logged by the task but is
  not reported back through `camera_server_start()`.
- The server is started once after the first IP. There is no stop/restart path on
  IP changes.
- Wi-Fi retry uses a one-shot task. A disconnect event arriving while that task
  still owns `s_retry_task` can be discarded, and the task clears the handle only
  after calling `esp_wifi_connect()`. This creates a source-level race that can
  leave no retry scheduled. The no-NVS physical run could not exercise it.

## Verified facts, hypotheses, and open runtime checks

Verified by physical runtime:

- firmware upload and application boot at `0x10000`;
- real ESP32-D0WDQ6-V3, 4 MB flash, external PSRAM;
- real OV2640 identity over SCCB;
- camera driver initialized VGA/JPEG with two PSRAM buffers;
- current NVS record is absent or incomplete;
- current BLE Mesh composition fails during initialization;
- driver emitted SOI errors and EOF event-queue overflow;
- no panic/reset/watchdog message during the additional 60-second idle window.

Verified only by source/build/host tests:

- AI-Thinker pin assignments;
- framebuffer return logic in current snapshot/RTSP callers;
- RTSP parser/SDP/RFC 2435 packetizer behavior covered by the single host test;
- bounded provisioning parser and constant-time secret comparison;
- firmware compiles with the installed ESP-IDF 5.3.2 API set.

Unverified:

- acquisition of even one valid physical JPEG frame;
- sustained FPS, dimensions/bytes from a returned frame, and heap trend;
- snapshot HTTP response from hardware;
- RTSP negotiation, RTP transmission, or decoded video from hardware;
- provisioned Wi-Fi connect/reconnect behavior;
- recovery after network loss or IP change;
- BLE provisioning exchange and NVS commit;
- concurrent/slow-client socket behavior and descriptor exhaustion;
- long-run reset, watchdog, stack, queue, and framebuffer stability;
- gateway-disconnected service behavior on a device with valid local Wi-Fi
  configuration.

Current hypotheses that must not be reported as root causes without Phase 01
evidence:

- core-0 BLE startup contention may contribute to camera EOF event-queue
  overflow;
- the SOI warnings may be transient sensor startup/desynchronization, but a real
  acquire/release test is required;
- internal heap may become marginal once Wi-Fi, HTTP, and two RTSP tasks are
  active, but no runtime heap data exists yet.

## Phase 01 work log

### 2026-07-15 — Phase start and source-grounding

- Read the Phase 01 brief and both Phase 00 completion reports completely before
  changing source. Continued from the exact current `node_camera` tree; no
  Phase 00 audit was repeated.
- Confirmed that `src/`, `include/`, and build configuration had no local
  modifications at Phase 01 start. The existing `docs/node_camera_phases/` and
  `watch_dog/` report trees remain untracked in the parent repository. Unrelated
  parent-repository changes are outside scope and were not touched.
- Queried the existing code graphs before source discovery. Current startup
  initializes the camera regardless of NVS state but creates no unprovisioned
  capture consumer. Current successful framebuffer ownership passes from
  `camera_capture_acquire()` to exactly one caller and ends only in
  `camera_capture_release()`; rejected driver frames are returned internally.
- Confirmed the already-observed BLE failure remains source-grounded in the
  current composition and that callback-registration/provisioning-enable return
  values are still unchecked. No Phase 2 runtime mesh behavior will be added.
- Physical Phase 01 build/upload/runtime evidence has not yet been collected.

### 2026-07-15 — Phase 01 implementation and pre-flash verification

- Added a network-independent local camera runtime that starts immediately
  after the camera initialization attempt and before either BLE Mesh or Wi-Fi.
  It performs one synchronous real-frame acquire/return before BLE startup,
  then runs as an unpinned priority-4 task with a 4096-byte stack, 200 ms
  success cadence, bounded 500-8000 ms failure/recovery backoff, and 10-second
  diagnostic windows. No existing priority or affinity was changed.
- The task copies only framebuffer metadata and returns the driver framebuffer
  before logging or delaying. It has no framebuffer queue and never copies,
  fabricates, or retains image data.
- Instrumented cumulative capture attempts/successes/failures, non-null driver
  framebuffer acquisitions, framebuffer returns (including internally rejected
  frames), outstanding ownership, invalid-release attempts, init/recovery
  attempts, real length/dimensions/format, marker-level JPEG validity, FPS,
  current/minimum total and internal heap, reset reason, task core/stack margin,
  BLE readiness, Mesh/config provisioning, Wi-Fi state, and gateway-config
  state. Gateway runtime is explicitly logged as `not_used`; no reachability is
  inferred and no AP/network architecture was added.
- Preserved exact-once ownership: successful acquire retains the serialization
  mutex until release; release returns the same driver pointer and clears the
  public handle. Recovery takes that mutex before driver deinit/reinit, so it
  cannot free a leased framebuffer. Counter snapshots guard underflow and emit
  an explicit `ownership_ok` invariant.
- Removed the unused BLE Mesh Configuration Client and second element while
  preserving the existing Configuration Server, vendor server, company ID,
  model ID, and opcodes in the sole primary element. The authoritative
  `PROV_REGISTER_COMP_EVT` result now gates provisioning enable; all immediate
  callback-registration and enable-request returns are checked, and readiness
  becomes true only after a successful asynchronous completion.
- Source-grounded the old BLE chain precisely: the non-primary Configuration
  Client fails internal initialization with `-EINVAL`; public Mesh init still
  returns `ESP_OK`; the premature provisioning-enable request then reaches
  uninitialized settings/advertising state. Decimal 4359 is the secondary
  `ESP_ERR_NVS_INVALID_HANDLE` (`0x1107`), followed by the invalid advertising
  queue, not the placement error itself.
- Aligned `sdkconfig.defaults` with the already-effective and physically
  baseline-tested 160 MHz CPU setting. The OTA application partition remains at
  `0x10000`; no partition file was changed.
- The first firmware compile caught an undeclared diagnostic-state variable;
  it was fixed before flashing. Fresh verification after the fix:
  host tests `1/1 PASS`; PlatformIO firmware build `SUCCESS`; RAM
  `83244/327680` bytes (25.4%); flash `1568384/2031616` bytes (77.2%).
- No Phase 01 image had been uploaded at this point in the work log.

### 2026-07-15 — Physical trial 1, early evidence

- Re-verified `/dev/serial/by-id/usb-1a86_USB_Serial-if00-port0` resolved to
  `/dev/ttyUSB0` and that no process held the port. The built firmware was
  1,568,752 bytes with SHA-256
  `fec564550b125f370f14a93794e685740cda821ecfa1dfcb4dfe426e9bbdcfe7`.
- PlatformIO physical upload returned success. A fresh post-upload monitor
  captured normal `POWERON_RESET` / `SPI_FAST_FLASH_BOOT`, the partition table,
  application load from `0x10000`, 160 MHz CPU runtime, 8 MB PSRAM detection
  with 4 MB mapped, and ESP-IDF 5.3.2 startup.
- The physical OV2640 was detected again at SCCB `0x30`; two 61,440-byte PSRAM
  framebuffers initialized in VGA/JPEG mode.
- Before BLE initialization began, the synchronous local-first probe acquired a
  real 640x480 `PIXFORMAT_JPEG` framebuffer of 16,734 bytes whose actual
  metadata plus SOI/EOI marker checks passed. It then returned the same lease:
  acquired=1, returned=1, outstanding=0, release_errors=0, ownership_ok=1.
- During BLE startup the driver again emitted one `EV-EOF-OVF` warning line and two
  `NO-SOI` lines. No priority or affinity was changed: subsequent application
  acquisition evidence is being used to determine impact rather than assuming
  the cause.
- The corrected one-element Mesh composition registered, provisioning enable
  completed, and the real device UUID was advertised. The former Configuration
  Client placement line, error 4359, and `Invalid adv queue` line did not recur.
- First three bounded 10-second capture windows after BLE startup each recorded
  50 successes, zero failures, 4.98-4.99 FPS, real 640x480 JPEG lengths, and
  exact cumulative ownership equality at 51/51, 101/101, and 151/151. BLE was
  ready while Wi-Fi and gateway configuration remained absent.
- At the third window: total/free heap 4,164,144 bytes, minimum 4,154,808;
  internal free 97,503 bytes, minimum 88,079; task stack high-water 2,000 bytes;
  no capture recovery, invalid release, panic, reset, or watchdog line. The
  bounded observation is still running for a longer trend.

### 2026-07-16 — Physical trial 1 completed

- The first active-capture observation ran through firmware uptime 192.861
  seconds and ended only because the host-side bounded monitor timeout expired.
  Exactly one intended normal boot was observed.
- Final counters were 951 successful public acquisitions, zero failures, 951
  non-null driver framebuffer gets, 951 application returns, zero outstanding,
  zero invalid/double-release attempts, and `ownership_ok=1`. No recovery was
  invoked. Every 10-second window reported 50 successes at 4.98-4.99 FPS.
- All sampled frames remained real 640x480 `PIXFORMAT_JPEG` framebuffers with
  positive lengths and passing metadata/SOI/EOI marker checks. This is
  marker-level validity, not a full JPEG decode claim.
- After BLE startup, current total heap remained exactly 4,164,144 bytes and
  current internal heap exactly 97,503 bytes at every captured interval.
  Minimums remained 4,154,808 and 88,079 bytes respectively. Runtime-task stack
  high-water settled from 2,000 to 1,824 bytes and then remained stable.
- BLE readiness remained true; Mesh/config provisioning, Wi-Fi, and gateway
  configuration remained false. Local capture therefore ran for the entire
  trial with no IP network and no gateway.
- No panic, abort, brownout, reboot, reset loop, task-watchdog message, capture
  failure, framebuffer starvation, or heap decline appeared. The only queue
  warning line was `EV-EOF-OVF` during BLE controller/Mesh startup. The driver
  throttles this warning after its first occurrence, so serial output does not
  prove an exact ISR-overflow event count.

### 2026-07-16 — Physical trial 2, temporary BLE-disabled comparison

- Temporarily skipped the unprovisioned BLE initialization call, built and
  uploaded a comparison-only image, and explicitly logged that diagnostic
  condition. The corrected BLE path was restored in source immediately after
  the bounded comparison; the comparison image is not the intended final
  firmware.
- The physical camera again initialized and produced a valid first real frame
  before any network: 640x480 JPEG, 16,416 bytes, acquired=1, returned=1,
  outstanding=0, ownership_ok=1.
- Across firmware uptime 52.054 seconds the comparison recorded 251 successful
  acquisitions, zero failures, 251 returns, 4.98-4.99 FPS, flat heap, no
  recovery, and no reset/watchdog failure.
- With BLE initialization absent, neither `EV-EOF-OVF` nor `NO-SOI` appeared.
  Compared with trial 1, this isolates the warning to the Bluetooth/Mesh startup
  interval strongly enough to reject a general sensor, ongoing capture, or
  framebuffer-return fault. It does not by itself prove which same-core BLE
  task/interrupt interval causes the one transient overflow.
- The source was restored to enable the corrected provisioning-only BLE path
  before the next build/upload cycle. No task priority or affinity has been
  changed solely from this comparison.

### 2026-07-16 — Final build, upload, and restored-BLE confirmation

- Engineering decision after the A/B trial: preserve existing camera and BLE
  priorities/affinities. The BLE-correlated event-queue warning is a bounded,
  driver-contained frame discard/resynchronization: driver source stops the
  current capture and returns to idle, malformed SOI frames are rejected, and a
  later VSYNC restarts acquisition. Moving only `cam_task` to core 1 would leave
  its ISR on the core that performed initialization and introduce cross-core
  queue wakeups. With zero public failures or recurrence after BLE-ready, that
  scheduling change was not justified for Phase 01.
- Final source check found no temporary comparison path. `git diff --check`
  passed. A fresh clean host build and CTest run passed 1/1 tests. A fresh final
  PlatformIO build succeeded with RAM 83,244/327,680 bytes (25.4%) and flash
  1,568,384/2,031,616 bytes (77.2%).
- Final artifacts: `firmware.bin` 1,568,752 bytes,
  `firmware.elf` 14,484,556 bytes, `bootloader.bin` 26,992 bytes,
  `partitions.bin` 3,072 bytes. Final firmware SHA-256:
  `fec564550b125f370f14a93794e685740cda821ecfa1dfcb4dfe426e9bbdcfe7`.
- Final physical upload used `/dev/ttyUSB0` and esptool 4.8.5. It identified an
  ESP32-D0WDQ6-V3 revision 3.0, 40 MHz crystal, and 4 MB flash. Exact verified
  writes were 26,992 bytes at `0x1000`, 3,072 bytes at `0x8000`, 8,192 bytes at
  `0xd000`, and 1,568,752 bytes at `0x10000`; every write reported `Hash of data
  verified`. NVS at `0x9000` was not erased or written.
- The final restored-BLE image booted normally from `0x10000`, detected the
  OV2640 and two PSRAM framebuffers, and acquired/returned a 16,205-byte
  640x480 JPEG before BLE initialization. Corrected BLE provisioning became
  ready; error 4359 and `Invalid adv queue` did not occur.
- The final confirmation ran through firmware uptime 102.501 seconds. Final
  counters were 501 successful acquisitions, zero failures, 501 framebuffer
  gets, 501 returns, zero outstanding, zero invalid releases, `ownership_ok=1`,
  and zero recovery attempts. Every interval was 4.98-4.99 FPS.
- Current heap stayed exactly 4,164,144 bytes total and 97,503 bytes internal in
  all final post-startup samples; minimums stayed 4,154,808 and 88,079 bytes.
  BLE remained ready with no network, no gateway configuration, and no Mesh or
  application provisioning record. No panic, reset, watchdog, starvation, or
  heap trend appeared.

## Phase 01 final status

Phase 01 physical acceptance criteria are met: real OV2640 capture is local and
network-independent; repeated real framebuffers are acquired and returned with
an observed zero-outstanding invariant; BLE provisioning success/failure cannot
gate the local capture task; bounded FPS/format/size/heap/reset/state diagnostics
are present; and active no-network runtime remained stable in both the 192.861
second primary run and the 102.501 second final-image confirmation.

The BLE-startup-correlated driver resynchronization warning remains recorded as
a contained risk, not hidden or claimed eliminated. It did not reach the public
capture API in either BLE-enabled run. Escalate to a `CONFIG_CAMERA_CORE1` A/B
experiment only if it recurs after BLE-ready, under Phase 02 radio load, or with
capture failures, FPS collapse, ownership drift, or heap instability.

## Phase 02 work log

### 2026-07-16 — Source grounding, host environment, and implementation

- Read both Phase 01 completion reports, this runtime report, and the complete
  Phase 02 specification before changing source. Phase 00/01 work was not
  repeated; the local-first runtime, exact framebuffer ownership model, BLE
  composition/readiness fixes, 160 MHz setting, and `0x10000` application
  offset remain preserved.
- CodeGraph/source inspection confirmed the unfinished Phase 02 defects: the
  one-shot Wi-Fi retry task could lose a disconnect event, first Got-IP waiting
  was unbounded, camera-server startup was one-shot and could report success
  before asynchronous RTSP bind/listen failure, control sends were unbounded,
  playing sessions refreshed activity from their own transmitted frames, and
  snapshot/RTP sends retained the driver framebuffer lease.
- Replaced the one-shot retry owner with a persistent retry worker, synchronized
  connection bits, 1-60 second exponential backoff, bounded 15-second Got-IP
  result windows, and explicit connect/disconnect/Got-IP/retry counters.
  Immediate `esp_wifi_connect()` failures and every disconnect now converge on
  the same armed worker; failed Wi-Fi initialization is reported without
  aborting the network-independent camera runtime.
- Replaced the indefinite first-IP loop with observable 10-second wait windows
  and bounded server-start retry. Authenticated camera services cannot start
  until the firmware has observed a real Got-IP state.
- RTSP listener bind/listen is now synchronous for initial readiness and a
  persistent listener retries fatal accept/listener failures with 500-8000 ms
  backoff. RTSP control sends have a one-second socket timeout. Public OPTIONS
  remains compatible, but pre-authentication OPTIONS cannot keep a scarce
  client slot alive indefinitely. Playing-session activity now reflects client
  control traffic rather than server-generated RTP.
- Snapshot and RTSP consumers copy each real captured JPEG into PSRAM and return
  the exact driver framebuffer before any HTTP/RTP send. Network stalls can
  retain only a bounded copied frame, never the driver lease or capture mutex.
  No fake/synthetic runtime frame path was added.
- Added bounded counters for Wi-Fi attempts/events, server starts, listener
  failures/restarts, authenticated method flow, snapshot outcomes, frame
  capture/transmit/drop/copy failures, RTP packets/bytes/send failures, control
  errors, client/slot lifecycle, RTSP-owned socket high-water, send latency,
  task stack margins, and framebuffer ownership. Logs contain no password or
  authentication key.
- Preserved the ten-socket ceiling explicitly: two RTSP sessions use at most
  seven descriptors, HTTPD has its listener/control pair, and HTTP is limited
  to one active snapshot client, fitting the configured maximum exactly.
- Expanded host protocol tests for all required methods, header boundaries,
  duplicate/invalid headers, RTP/JPEG packet boundaries, sender failures,
  malformed JPEG structures, and state behavior on packetization failure.

Current verification:

```text
cmake -S test -B test/build
cmake --build test/build --clean-first
ctest --test-dir test/build --output-on-failure
Result: 1/1 passed, 0 failed

/home/huynn/.platformio/penv/bin/pio run -e esp32cam
Result: SUCCESS
RAM: 83,492 / 327,680 bytes (25.5%)
Flash: 1,574,564 / 2,031,616 bytes (77.5%)
```

- `/dev/ttyUSB0` and its expected generic CH340 by-id link are present,
  writable, and currently unclaimed. PlatformIO 6.1.19, ESP-IDF 5.3.2,
  esptool 4.8.5, FFmpeg 6.1.1, GStreamer 1.24.2 with `rtpjpegdepay`/`jpegdec`,
  Pillow, and OpenCV are installed.
- Physical upload/runtime evidence for the Phase 02 source is not yet recorded
  at this checkpoint.
- Real network acceptance is presently blocked by configuration, not tooling:
  Phase 01 proved that device NVS is absent/incomplete, normal firmware upload
  preserves NVS, and no authorized provisioning payload or NVS image containing
  legitimate Wi-Fi plus camera authentication configuration exists in scope.
  Host Wi-Fi profiles were detected but their names/secrets were not accessed.
  No credential will be extracted, invented, hardcoded, or printed to bypass
  this requirement.

### 2026-07-16 — Phase 02 final build and physical upload

- A current PlatformIO build against Espressif32 53.3.11 / ESP-IDF 5.3.2
  completed successfully. Final usage was 83,508/327,680 bytes RAM (25.5%) and
  1,575,724/2,031,616 bytes application flash (77.6%).
- Final Phase 02 artifacts were:

  ```text
  bootloader.bin  26,992 bytes
    SHA-256 399217fb9e3afabd90fd85fe929ba201c1debbdb32a05850022c5b12e107fca3
  partitions.bin   3,072 bytes
    SHA-256 34e04cbdd359dc4d3cfc3b0237762da1d3a0d8cf8aa729280eecfbaae9fb9ddb
  firmware.bin  1,576,096 bytes
    SHA-256 971caf03f963ff67c33f3c4b05820e773d8499369393cb7ec1a28e1f53e98e00
  firmware.elf 14,525,520 bytes
    SHA-256 9629ed48cc22bd8e0fbd26f1ada64d9c8020e99a4221ba8c07498ddb31958968
  ```

- Immediately before upload, `/dev/ttyUSB0` was present and writable, its
  generic CH340 by-id link resolved to the same port, and no serial holder was
  found. The physical command
  `/home/huynn/.platformio/penv/bin/pio run -e esp32cam -t upload
  --upload-port /dev/ttyUSB0` exited successfully through esptool 4.8.5.
- Image mapping was bootloader at `0x1000`, 3,072-byte partition table at
  `0x8000`, 8,192-byte OTA data at `0xd000`, and the 1,576,096-byte application
  at `0x10000`. NVS at `0x9000` was not erased or written.
- The selected partition table still defines `ota_0` at `0x10000` with size
  `0x1f0000`. `partitions.csv` is currently masked by an ancestor `*.csv`
  ignore rule; this remains an explicit reproducibility/handoff risk.

### 2026-07-16 — Flashed Phase 02 no-provisioning physical run

- A bounded pyserial monitor used DTR inactive plus RTS toggling to select
  normal boot. Those host actions produced two early `POWERON_RESET` lines;
  the second complete boot is the recorded measurement window. No autonomous
  reset followed it.
- The device booted ESP-IDF 5.3.2 from `0x10000`, ran at 160 MHz, detected 8 MB
  PSRAM with 4 MB mapped, identified the physical OV2640 at SCCB `0x30`, and
  allocated two 61,440-byte PSRAM framebuffers in VGA/JPEG mode.
- The first real local frame was 16,562 bytes at 640x480 JPEG with valid actual
  metadata/SOI/EOI. The exact driver lease was returned before continuing.
- Corrected BLE composition/provisioning became ready. Error 4359 and `Invalid
  adv queue` did not recur. One visible `EV-EOF-OVF` and one `NO-SOI` appeared
  during BLE startup only. They caused no public capture failure or recovery;
  no priority or affinity was changed.
- The final sampled firmware uptime was 123.355 seconds:

  ```text
  capture_success=601  capture_failure=0
  fb_acquired=601      fb_returned=601
  fb_outstanding=0     release_errors=0  ownership_ok=1
  recovery_attempts=0  window_fps=4.94
  heap_current=4,164,148  heap_minimum=4,154,808
  internal_heap_current=97,115  internal_heap_minimum=87,687
  camera_runtime_stack_hwm=1,652 bytes
  ```

- Intermediate cumulative samples were 51/51 at 12.145 seconds, 101/101 at
  22.255, 151/151 at 32.365, 201/201 at 42.475, 251/251 at 52.585, 301/301 at
  62.695, 351/351 at 72.805, 401/401 at 82.915, 451/451 at 93.025, 501/501 at
  103.135, and 551/551 at 113.245. Every interval had zero failures and 4.94
  FPS. Sampled real JPEG lengths varied with the scene; they were not a fixed
  synthetic payload.
- Current total and internal heap remained exactly flat at every periodic
  post-startup sample. No panic, abort, brownout, task-watchdog event, capture
  recovery, ownership drift, heap decline, or autonomous reboot appeared.
- Runtime truthfully reported `config_provisioned=0`, Wi-Fi uninitialized,
  IPv4 `none`, server not started, snapshot not bound, RTSP not bound, zero
  server clients/sockets, and zero media/network counters. This proves local
  capture preservation only; it is not snapshot/RTSP evidence.

### 2026-07-16 — Independent host media probes prepared

- Added `tools/rtsp_decode_probe.py`. It accepts only an IPv4 RTSP URL, prompts
  for the configured 64-hex key using no-echo `/dev/tty`, performs authenticated
  OPTIONS/DESCRIBE/SETUP/PLAY/session-OPTIONS/TEARDOWN with bounded control
  transactions, and sends the actual UDP RTP/JPEG payload type 26 to
  `rtpjitterbuffer -> rtpjpegdepay -> jpegdec -> videoconvert -> RGB appsink`.
  It succeeds only after at least one post-decoder RGB sample and the complete
  control/cleanup flow; it has no fallback-frame path.
- Added `tools/snapshot_probe.py`. It securely prompts for the same configured
  key, performs bounded authenticated `GET /api/snapshot`, requires HTTP 200,
  `image/jpeg`, and a bounded nonempty body, then requires Pillow verify plus a
  fresh full load and decoded pixel access. Optional output is explicit-only,
  mode 0600, no-follow, and no-overwrite.
- Both tools passed Python compilation and `python3 -m pyflakes`. Their help,
  input/parser paths, and no-network validation passed. The GStreamer tool
  passed real element creation, bound UDP socket handoff, PLAYING transition,
  and shutdown. The snapshot tool passed valid full JPEG decode and invalid
  JPEG rejection. These are host/tool checks, not physical network successes.
- The key has no argv, environment, URL, file, or diagnostic input path in
  either probe. Core dumps are disabled best-effort. No real secret was used.

### 2026-07-16 — Phase 02 stop decision

- Phase 02 acceptance requires a real Got-IP address, authenticated snapshot,
  real OPTIONS/DESCRIBE/SETUP/PLAY/RTP-JPEG/TEARDOWN, independent decoded video,
  disconnect/reconnect, slow/client-slot pressure, gateway-disconnected RTSP,
  and BLE/Wi-Fi/RTSP coexistence evidence.
- The physical NVS record remains absent/incomplete after the normal upload.
  No authorized provisioning payload or approved NVS image containing
  legitimate Wi-Fi and camera-auth configuration is available in scope.
  Therefore the device has no reachable snapshot or RTSP endpoint.
- Host Wi-Fi profile names/secrets were intentionally not read. Credentials,
  keys, addresses, IP state, packets, decoded frames, and metrics were not
  inferred or fabricated. Authentication was not weakened and AP mode was not
  invented.
- Phase 02 is consequently **BLOCKED, NOT COMPLETE**. Phase 03 through Phase 05
  were not started. Resume Phase 02 only after authorized provisioning, then
  execute and record both real probes plus reconnect/load/coexistence cases.

### 2026-07-16 — Phase 02 resumed: secure local Wi-Fi portal, pre-flash evidence

- Read the complete current Phase 02 specification, both Phase 02 completion
  reports, and this full runtime report before changing source. Phase 00/01 and
  the completed media/runtime work were not repeated. Work remained inside
  `node_camera`; Phase 03 was not opened.
- Inspected the installed ESP-IDF 5.3.2 headers and examples before using the
  real `wifi_ap_config_t`/`wifi_sta_config_t` limits, `WIFI_MODE_APSTA`,
  `WIFI_AUTH_WPA2_WPA3_PSK`, `esp_wifi_set_storage(WIFI_STORAGE_RAM)`, blocking
  scan/list retrieval, `esp_netif_get_ip_info`, HTTP server request/body APIs,
  accepted-socket address inspection, and HMAC-SHA-256. The effective build has
  both `CONFIG_ESP_WIFI_SOFTAP_SUPPORT=y` and
  `CONFIG_ESP_WIFI_SOFTAP_SAE_SUPPORT=y`.
- Added a temporary local portal that activates only for absent STA fields,
  exhausted bounded stored-credential attempts, or an authenticated local
  `POST /api/provisioning/start`. Normal-LAN requests can activate it only with
  the existing camera key. Page, status, scan, and credential handlers then
  fail closed unless `getsockname()` reports the actual SoftAP interface IPv4.
- The SoftAP is never intentionally open. Its broadcast name is device-specific
  (`NodeCam-XXXXXX`), while its 24-character WPA2/WPA3 credential is HMAC-derived
  from the existing 64-hex camera key and that SSID. Firmware never logs or
  returns the key, AP credential, submitted STA password, or request body. A
  random secured placeholder AP configuration prevents a transient open AP
  while the live mode changes from STA to APSTA. Wi-Fi driver configuration is
  RAM-only; the application NVS abstraction remains the credential authority.
- Added responsive embedded HTML/CSS/JS with truthful ready/scanning/saving/
  connecting/retrying/connected/failed states, nearby SSID scan results, manual
  SSID entry, masked password input, no saved-password response, no-store and
  browser hardening headers, a per-boot CSRF token, a 320-byte form-body limit,
  strict content type, exact two-field parsing, percent-decoding validation,
  UTF-8 printable SSID validation, and actual 32-byte SSID / 8-63 printable
  passphrase limits.
- Candidate Wi-Fi values are written only to `wifi_new_ssid` and
  `wifi_new_pass`, committed, reopened, and compared before connection. Three
  bounded real connection attempts run while the AP remains available. Active
  `wifi_ssid`/`wifi_pass` are updated and read-back verified only after a real
  Got-IP event. Commit verification failure requests rollback to the prior pair
  and verifies it; connection failure discards staging and leaves the prior
  active pair intact. No full partition erase occurs. The former full-config
  failure path no longer erases the `storage` namespace.
- A shared HTTP-server design preserves the ten-socket budget: after camera
  services start, portal handlers reuse the single-client snapshot HTTPD.
  Before camera services exist, a bounded one-client standalone portal server
  is used. On successful candidate verification it stops, AP mode is removed,
  the derived AP credential is zeroed, and the existing server supervisor may
  start snapshot/RTSP if the complete non-Wi-Fi record also validates.
- Added no-echo host helpers to derive the per-device AP credential and activate
  the authenticated reconfiguration endpoint without putting the camera key in
  argv, URLs, environment variables, files, or ordinary stdout. The activation
  response contains SSID and portal URL only.
- Added runtime counters for AP starts/stops and associated stations, retry
  exhaustion, portal requests/errors/interface and CSRF rejection, scans,
  submissions, staging failures, and candidate success/failure. Existing
  camera, ownership, heap, Wi-Fi, media, socket, and watchdog diagnostics remain.

Pre-flash verification:

```text
Host CTest: 1/1 passed, 0 failed
Portal parser: valid/reversed/escaped forms; duplicate/unknown/malformed fields;
               encoded NUL; 32/63-byte limits; over-limit and body-cap rejection
Python: py_compile and pyflakes passed for all three new secure helpers
HMAC helper known vector: passed
git diff --check -- .: passed
ESP-IDF 5.3.2 PlatformIO build: SUCCESS
RAM:   84,012 / 327,680 bytes (25.6%)
Flash: 1,597,628 / 2,031,616 bytes (78.6%)
```

Current pre-flash artifacts:

```text
bootloader.bin  26,992 bytes
  SHA-256 26b6d1b14e9b3807f1b2d764d3f6632811a7a63bece706d9ad9190bfa78487bb
partitions.bin    3,072 bytes
  SHA-256 34e04cbdd359dc4d3cfc3b0237762da1d3a0d8cf8aa729280eecfbaae9fb9ddb
firmware.bin  1,598,000 bytes
  SHA-256 7092e1164e63bd3edd72bb895d4581a62705db12188f03ea04b854e793fc90bf
firmware.elf 14,620,000 bytes
  SHA-256 de7882ed7aa933db163e05d6ebfb1d0fdad73557f0052be29bdcaed0ca627bc0
```

This checkpoint is host/build/static evidence only. The new image has not yet
been uploaded, no AP/STA state is claimed, and snapshot/RTSP physical acceptance
remains pending.

### 2026-07-16 — Portal physical trial 1: BLE/Wi-Fi heap conflict found

- The pre-flash image above uploaded successfully and booted normally from
  `0x10000`; NVS at `0x9000` remained outside the upload map. PlatformIO monitor
  first selected download boot while DTR was active, then DTR was made inactive
  and RTS was pulsed to obtain the recorded `SPI_FAST_FLASH_BOOT` run.
- Physical OV2640/VGA/JPEG capture remained local-first. The first real frame
  was 9,294 bytes at 640x480 with valid markers and exact 1/1 acquire/return.
  Through 52.680 seconds it reached 251/251 acquire/return, zero public capture
  failures, zero outstanding leases, zero release errors, 4.93-4.98 FPS, no
  recovery, and no panic/reset/watchdog event.
- The incomplete record selected BLE Mesh, which became ready. The first design
  then attempted to initialize Wi-Fi concurrently so it could offer recovery.
  The physical ESP32 had insufficient internal heap for that combination:

  ```text
  wifi:malloc buffer fail
  wifi:Expected to init 10 rx buffer, actual is 0
  WIFI_MANAGER: Wi-Fi initialization failed ... ESP_ERR_NO_MEM
  ```

  Wi-Fi correctly remained uninitialized, AP/HTTP/snapshot/RTSP remained
  stopped, and local capture continued. Current heap recovered to 83,035 bytes
  internal, but the one failed initialization drove the observed internal
  minimum to 31 bytes. This is a real failed portal trial, not AP evidence.
- Source was then changed to keep the two provisioning transports as exclusive
  boot modes on this hardware: an incomplete node without secure AP auth
  material (or still needing non-Wi-Fi fields) uses the preserved BLE bootstrap;
  a node with valid auth material but missing STA fields uses Wi-Fi plus the
  secured portal; a complete node uses STA and can reopen the portal through the
  authenticated HTTP trigger. Full BLE Mesh and Wi-Fi are no longer started
  concurrently. No existing task priority, core affinity, or camera setting was
  changed.

### 2026-07-16 — Corrected final image upload and physical blocker confirmation

- Rebuilt after the exclusive-mode correction: host CTest passed 1/1,
  `git diff --check -- .` passed, and PlatformIO/ESP-IDF 5.3.2 returned
  `SUCCESS` at 84,012/327,680 bytes RAM (25.6%) and
  1,597,896/2,031,616 bytes application flash (78.7%). The normal upload to
  `/dev/ttyUSB0` returned success. The boot partition table and runtime again
  confirmed `nvs` at `0x9000` and the new application at `0x10000`; the upload
  did not erase or write NVS.
- Final artifacts for the physically running image:

  ```text
  bootloader.bin  26,992 bytes
    SHA-256 26b6d1b14e9b3807f1b2d764d3f6632811a7a63bece706d9ad9190bfa78487bb
  partitions.bin   3,072 bytes
    SHA-256 34e04cbdd359dc4d3cfc3b0237762da1d3a0d8cf8aa729280eecfbaae9fb9ddb
  firmware.bin  1,598,256 bytes
    SHA-256 7905dfde9c7b97a63323f00099ff37c8692b096bf76e2f5541e5c2b9b9b8cefa
  firmware.elf 14,620,816 bytes
    SHA-256 a568093033d2b42b3a9a680ecf5650dad4c6ee4a4ff8744a21e2e887eb17f5df
  ```

- On the corrected physical boot, the firmware reported the decisive state
  without reading or printing any secret:

  ```text
  config_provisioned=0
  mode=ble_bootstrap
  secure_ap_material_available=0
  wifi_init=0
  provisioning AP active=0
  ```

  This means the preserved NVS contains neither a complete application record
  nor the 64-hex authentication material from which the non-universal AP
  credential must be derived. Starting an AP on this device now would require
  an open, universal, predictable, or logged credential and would violate the
  security requirements. The existing BLE Mesh bootstrap is ready and is the
  only secure path to establish the initial legitimate record.
- The corrected boot did not attempt Wi-Fi and had no heap collapse. The real
  first frame was 9,288 bytes at 640x480 JPEG, followed by a bounded run through
  firmware uptime 103.320 seconds:

  ```text
  capture_success=501  capture_failure=0
  fb_acquired=501      fb_returned=501
  fb_outstanding=0     release_errors=0  ownership_ok=1
  recovery_attempts=0  window_fps=4.93-4.99
  heap_current=4,164,548  heap_minimum=4,155,176
  internal_heap_current=96,543  internal_heap_minimum=87,171
  camera_runtime_stack_hwm=1,548 bytes
  ble_ready=1  mesh_provisioned=0
  ```

  Current heap values were flat in every sampled interval. No panic, abort,
  brownout, task-watchdog event, autonomous reset, capture recovery, public
  capture failure, or ownership drift occurred. Two `NO-SOI` lines remained
  confined to BLE startup and did not reach the public capture API.
- Phase 02 remains blocked at the legitimate-input gate. Real secured SoftAP,
  browser credential submission, STA Got-IP, AP shutdown, snapshot decode,
  RTSP decode, and network recovery/pressure tests cannot be executed until a
  legitimate initial BLE record supplies the camera authentication key and the
  other non-Wi-Fi fields. No Phase 03 work was started and neither Phase 02
  completion report was changed to a passing result.
### 2026-07-16 — Phase 02 scheduling/resource audit resumed

- Re-read both Phase 02 reports, the runtime report, current source/diff,
  effective sdkconfig, PlatformIO configuration, CodeGraph, and the installed
  ESP-IDF 5.3.2 FreeRTOS/heap/task-watchdog headers and source. Phase 00/01
  work was preserved and Phase 03 was not started.
- The prior physical failure is specifically at Wi-Fi's ten configured static
  RX buffers: with camera and BLE Mesh already active, Wi-Fi allocated zero of
  ten, returned `ESP_ERR_NO_MEM`, and drove minimum internal heap to 31 bytes.
  The safe exclusive default remains selected; no error is suppressed.
- Added PSRAM-backed task snapshots and stage heap telemetry. Each snapshot
  reports task name, priority, state, affinity/core, stack high-water mark, and
  actual task-watchdog subscription. Each stage reports current/minimum total
  and internal heap, largest internal block, DMA heap/largest block, PSRAM
  heap/largest block, and task count. Snapshots occur after app startup and at
  bounded 30-second intervals; they do not feed the watchdog.
- Enabled the ESP-IDF 5.3.2 FreeRTOS trace facility required by
  `uxTaskGetSystemState()`. The snapshot allocation is bounded by current task
  count plus four and is placed in PSRAM. No camera setting, task priority,
  core affinity, Wi-Fi/BLE protocol buffer count, or partition offset changed.
- Static/build verification: PlatformIO with ESP-IDF 5.3.2 returned SUCCESS;
  RAM 84,396/327,680 bytes (25.8%), flash 1,601,296/2,031,616 bytes (78.8%).
  Physical upload/runtime evidence for this instrumentation follows below.

Physical safe-baseline validation:

- Normal PlatformIO upload to `/dev/ttyUSB0` succeeded. The boot log confirmed
  NVS at `0x9000`, `ota_0` at `0x10000`, ESP-IDF 5.3.2, and 4 MB mapped PSRAM.
- Internal heap by stage was 179,935 bytes at app entry, 139,859 after camera
  driver initialization, 135,407 after the local runtime task, and 83,667 after
  BLE Mesh initialization returned. The BLE stage therefore retained about
  51,740 bytes of additional internal heap. Its minimum was 83,239 bytes and
  largest internal/DMA block remained 77,824 bytes before task-snapshot work.
- The first real frame was 9,281 bytes, 640x480 JPEG with valid markers and
  exact 1/1 acquire/return. At 32.431 seconds: 151/151 acquire/return, zero
  failures, zero outstanding, zero release errors, 4.93-4.99 FPS, and no
  recovery/reset/watchdog event. Two `NO-SOI` driver lines occurred only during
  BLE startup and did not reach the public capture API.
- Fourteen tasks were observed after BLE startup. Driver/radio tasks were all
  pinned to core 0: `cam_task` priority 23/HWM 3512 bytes, `btController`
  23/2028, `hciT` 22/1544, `BTU_TASK` 20/2992, `mesh_adv_task` 20/2024-2088,
  and `BTC_TASK` 19/1472. `camera_local_runtime` remained unpinned at priority
  4 with a 1412-byte minimum HWM. Only `IDLE0` and `IDLE1` were subscribed to
  the configured five-second task watchdog; the monitor does not subscribe or
  feed itself.
- At the 30-second snapshot, current/minimum internal heap was 88,275/79,007
  bytes and largest internal/DMA block was 73,728 bytes. PSRAM remained
  4,068,512 bytes free with a 4,063,232-byte largest block. The temporary
  PSRAM task-status array was released. Wi-Fi, portal, snapshot, and RTSP were
  truthfully inactive in this safe baseline.

### 2026-07-16 — Controlled camera then Wi-Fi-driver experiment

- Added compile-time diagnostic startup profiles for camera-only, camera+BLE,
  camera+Wi-Fi, camera->BLE->Wi-Fi, and camera->Wi-Fi->BLE. Profile zero remains
  the production behavior. Diagnostic profiles explicitly disable credential
  use, portal/server start, and NVS writes and log a warning; they exist only to
  make isolated physical A/B images reproducible.
- Built profile 3 (`camera -> Wi-Fi driver`) with
  `NODE_CAMERA_EXPERIMENT_PROFILE=3`, uploaded normally to `/dev/ttyUSB0`, and
  preserved NVS at `0x9000`. The application still loaded from `0x10000`.
- Camera runtime before Wi-Fi had 168,763 bytes internal heap and a 110,592-byte
  largest internal/DMA block. Wi-Fi initialized all configured buffers:
  10 static RX buffers of 1600 bytes, 32 dynamic RX buffers, 5 static management
  RX buffers, 32 management short buffers, 16 static TX buffers, and 32 TX
  cache buffers. No `malloc buffer fail` or `ESP_ERR_NO_MEM` occurred.
- Immediately after Wi-Fi initialization, internal heap was 38,767 bytes,
  minimum 37,735, and largest internal/DMA block 36,864 bytes. The stage used
  about 129,996 bytes of current internal heap. At 32 seconds, current/minimum
  internal heap was stable at 43,359/34,171 bytes and largest block 32,768.
- Wi-Fi created `wifi` priority 23/core 0/HWM 4468 bytes, `sys_evt` priority
  20/core 0/HWM 1864, `tiT` priority 18/unpinned/HWM 2700-2876, and the
  application `wifi_retry` priority 4/unpinned/HWM 2572. Camera driver remained
  priority 23/core 0/HWM 3504; local runtime remained unpinned priority 4.
- No credentials were loaded, no connection was requested, and truthful state
  remained `wifi_init=1`, `should_connect=0`, `Got-IP=0`, portal/server/RTSP=0.
  Camera reached 151/151 exact acquisitions/returns with zero failures,
  outstanding leases, release errors, or recovery, at 4.93-4.99 FPS. No
  `EV-EOF-OVF`, `NO-SOI`, watchdog, reset, or heap trend occurred.
- The diagnostic image was not retained. A clean profile-zero build succeeded
  at RAM 84,396/327,680 and flash 1,601,392/2,031,616, was uploaded, and a fresh
  boot physically confirmed the normal BLE-bootstrap path, `0x10000` app,
  `0x9000` NVS, a real 9,183-byte VGA/JPEG frame with exact return, BLE ready,
  and 83,667 bytes internal heap after BLE initialization.

### 2026-07-16 — Controlled camera then BLE then Wi-Fi-driver experiment

- Built diagnostic profile 4 and physically uploaded it to `/dev/ttyUSB0`.
  NVS at `0x9000` was outside the write map and the application loaded from
  `0x10000`. The profile loaded no credential, requested no connection, started
  no AP/server, and performed no application NVS write.
- Before BLE initialization, current internal heap was 136,191 bytes with a
  77,824-byte largest internal/DMA block. BLE became ready and left 84,455
  bytes current, 83,959 minimum, and the same 77,824-byte largest block with
  14 tasks.
- One second later Wi-Fi initialization created its driver/event/retry tasks and
  reached the configured buffer allocation sequence, but failed on the first
  static RX allocation. The physical driver reported `malloc buffer fail`,
  `Init static rx buffer num: 0`, `Expected to init 10 rx buffer, actual is 0`,
  and the application received `ESP_ERR_NO_MEM`. This is fresh reproduction of
  the original root cause under an explicitly isolated startup order.
- The failed attempt drove minimum internal heap to 451 bytes. Cleanup returned
  current internal heap to 70,699 bytes, but ESP-IDF also reported failed Wi-Fi
  RX-callback unregister/driver deinitialization (`0x3001`), so the failed-init
  state is not suitable for retrying in place. Seventeen tasks remained,
  including partial Wi-Fi `sys_evt`, `tiT`, and application retry ownership.
- The local camera remained operational after the failure: first frame was a
  real 9,148-byte 640x480 JPEG with exact return, and the first 10-second window
  reached 51/51 acquisitions/returns, zero failures/outstanding/release errors,
  4.99 FPS, and zero recovery. No reset or watchdog event occurred. Wi-Fi state
  truthfully remained uninitialized and BLE remained ready.
- This experiment proves camera+full BLE Mesh leaves insufficient internal RAM
  for the configured Wi-Fi driver even before association, portal, sockets, or
  media services. It does not justify reducing buffers blindly and it does not
  prove the reverse startup order or clean BLE-shutdown fallback yet.
- The diagnostic image was removed immediately. A clean profile-zero build
  succeeded at RAM 84,396/327,680 and flash 1,601,392/2,031,616 and was uploaded
  to restore the safe exclusive BLE-bootstrap firmware.

### 2026-07-16 — Controlled camera then Wi-Fi-driver then BLE experiment

- Built and uploaded diagnostic profile 5 to test the reverse order using the
  same full image containing both Wi-Fi and BLE Mesh code. NVS remained at
  `0x9000`, the application loaded from `0x10000`, and no credentials, AP,
  connection, server, or application NVS write were used.
- Before Wi-Fi, current internal heap was 136,191 bytes with a 77,824-byte
  largest internal/DMA block. Wi-Fi successfully allocated all configured
  buffers, including 10/10 static RX buffers, but afterward only 6,187 bytes
  current internal heap remained (5,967 minimum; 5,888 largest block).
- One second later, with current internal heap 6,043 bytes and a 5,888-byte
  largest block, `esp_bt_controller_init()` failed immediately with
  `ESP_ERR_NO_MEM`. After failure the stage reported 5,911 bytes current,
  3,507 minimum, and a 5,632-byte largest internal/DMA block. BLE never became
  ready.
- The camera's existing 24 KiB internal-memory safety floor correctly rejected
  captures rather than entering the driver with unsafe memory. The first
  diagnostic interval therefore recorded only 1 successful periodic capture
  and 5 deliberate low-memory failures (2/2 total exact framebuffer returns),
  approximately 0.06 FPS, zero ownership drift, and no recovery/reset/watchdog
  event. This is a camera-service regression and makes the reverse-order
  concurrent state unacceptable even before Wi-Fi association or BLE Mesh
  provisioning traffic.
- Profile 3 previously appeared to leave about 38 KiB after Wi-Fi because its
  compile-time constant allowed the linker to garbage-collect unreachable BLE
  objects. Profile 5 is the valid coexistence-image measurement: merely linking
  and retaining both subsystem paths consumes enough internal static memory
  that Wi-Fi leaves only about 6 KiB dynamic margin. The isolated profile-3
  result remains valid only for a Wi-Fi-exclusive image.
- Both tested simultaneous startup orders are now physically rejected:
  BLE->Wi-Fi fails Wi-Fi at static RX buffer 0/10; Wi-Fi->BLE fails the BT
  controller and starves the camera safety margin. Startup order alone cannot
  provide stable camera+BLE+Wi-Fi operation with the current safe protocol and
  camera configuration.
- The diagnostic image was removed immediately. A clean default profile-zero
  image was rebuilt and uploaded to restore the safe exclusive BLE-bootstrap
  firmware; no protocol buffer, priority, affinity, camera setting, or
  partition offset was changed.

### 2026-07-16 — Event coordinator and bounded future-sink pipeline

- Added one FreeRTOS event group for camera-ready, BLE-ready, Wi-Fi-started,
  Got-IP, portal-active, RTSP-ready, reconfigure, and shutdown state. Waits are
  caller-bounded; no clear-on-exit ownership or indefinite wait was introduced.
- Added a future storage fan-out abstraction with a two-job queue and a hard
  192 KiB retained-JPEG ceiling. A real JPEG is copied to PSRAM only when at
  least one sink is enabled, and the driver framebuffer is returned immediately
  after the bounded submit. Queue-full, retained-memory-full, and allocation
  failure all drop only the optional job.
- SD and authenticated web-upload sinks remain deliberately disabled. No card
  was supplied and no production upload API contract was supplied, so the
  firmware does not assign SD pins, mount a card, invent an endpoint, or claim
  either sink works. If an unfinished sink is compile-time enabled, its worker
  rejects and frees the bounded job rather than retrying forever.
- Host configure/build/CTest passed (1/1), `git diff --check -- .` passed, and
  the normal image rebuilt and uploaded to `/dev/ttyUSB0`. Physical boot again
  showed NVS at `0x9000`, the application loaded from `0x10000`, ESP-IDF 5.3.2,
  160 MHz, and 8 MB PSRAM detected (4 MB mapped).
- Normal BLE-bootstrap runtime after the additions remained stable through
  151/151 framebuffer acquisitions/returns: zero outstanding, zero release
  errors, zero capture failures, 640x480 JPEG, and 4.92-4.99 FPS. At 32.6 s the
  pipeline reported `sinks=0x0`, `queue=0/2`, `submitted=151`, `copied=0`,
  `no_sink=151`, zero drops/allocation/sink failures, and `retained=0/196608`.
  This physically proves the disabled abstraction makes no frame copy and does
  not retain camera ownership.
- Event bits were `0x03` (camera-ready plus BLE-ready). Internal heap was
  88,191 bytes current and 79,035 minimum after BLE; the local runtime stack
  high-water mark was 1,416 bytes. No watchdog reset, recovery, EV-EOF-OVF, or
  NO-SOI was observed in this bounded post-change run.

### 2026-07-16 — Clean BLE shutdown and memory-release fallback experiments

- Verified the installed ESP-IDF 5.3.2 lifecycle implementation before use.
  `esp_ble_mesh_deinit()` preserves settings when `erase_flash=false` and waits
  for Mesh deinit completion; the supported sequence is Mesh deinit, Bluedroid
  disable/deinit, controller disable/deinit, then optional
  `esp_bt_mem_release(ESP_BT_MODE_BTDM)`. The installed header explicitly says
  the final memory release is irreversible until reboot.
- Implemented `ble_mesh_handler_shutdown(release_memory)`. It checks every
  lifecycle return, requires controller `IDLE`, preserves Mesh flash, updates
  readiness truthfully, and logs whether the irreversible release occurred.
  Added diagnostic profiles 6 and 7 to compare shutdown without and with static
  memory release before starting Wi-Fi.
- Profile 6 physically proved ordinary clean shutdown is functionally correct:
  Mesh deinit completed, Bluedroid/controller stopped, task count fell from 14
  to 9, and internal heap recovered from 84,455 to 135,871 bytes. However, BLE
  BSS/data remained reserved. Wi-Fi initialized 10/10 static RX buffers but
  left only 6,059 bytes internal heap (5,843 minimum; 5,120 largest block), and
  camera capture hit its 24 KiB safety floor. Clean deinit without memory
  release is therefore not a safe fallback.
- Profile 7 repeated the same shutdown and then called the documented
  irreversible memory release. Internal heap rose from 84,455 before shutdown
  to 204,071 bytes afterward; the observed minimum was 152,187 and task count
  returned to 9. BLE readiness became false and a warning explicitly stated it
  cannot restart before reboot.
- After released-BLE shutdown, Wi-Fi initialized all configured buffers without
  allocation error. It left 74,067 bytes current internal heap, 56,891 minimum,
  a 53,248-byte largest block, and 13 tasks. At the first diagnostic window,
  current/minimum internal heap was 78,659/56,375 bytes.
- Local capture remained stable through BLE startup, shutdown, irreversible
  release, and Wi-Fi startup: first frame was a real 12,084-byte 640x480 JPEG;
  the 10-second window reached 51/51 exact acquisitions/returns, zero failures,
  outstanding leases, release errors, or recovery, at 4.99 FPS. No reset or
  watchdog event occurred. Two `NO-SOI` lines were confined to BLE startup.
- The physical result selects the viable transition architecture:
  camera starts first -> BLE bootstrap -> commit provisioning -> preserve Mesh
  settings and fully deinit BLE -> release BTDM memory -> start Wi-Fi. BLE
  reconfiguration after this point requires a deliberate reboot into BLE mode;
  Wi-Fi changes remain available through the secure local portal once valid
  authentication material exists.
- Both diagnostic images were removed. The default profile-zero image was
  rebuilt at RAM 84,396/327,680 and flash 1,601,616/2,031,616 and uploaded to
  restore the safe BLE-bootstrap firmware with NVS untouched at `0x9000` and
  application at `0x10000`.

### 2026-07-16 — Completion audit: coordinator, sink isolation, and callback bounds

- Re-read the authoritative resumed Phase 02 brief and all three required
  reports, then audited the current implementation against requirements A-L.
  Phase 03 and both sibling node projects remain untouched.
- Expanded the coordinator event group to represent camera-ready, BLE
  starting/ready/stopping, Wi-Fi starting/Got-IP/failed, portal-active,
  RTSP-ready, storage-ready, reconfiguration-request, and shutdown-request.
  Transition, bounded-wait, timeout, and forward-progress counters are exposed.
  Wi-Fi disconnect/Got-IP/retry-exhaustion callbacks update bits without doing
  blocking work.
- Replaced the single placeholder sink worker with independently registered SD
  and web-upload workers, each with its own depth-two queue, timeout contract,
  queue high-water, enqueue/dequeue/success/failure, latency, stack, and
  forward-progress telemetry. One PSRAM JPEG copy is reference-counted across
  enabled sinks and released after the last consumer. A full slow-sink queue
  drops only that sink's delivery; it cannot block the other sink or retain the
  driver framebuffer. Total retained JPEG storage remains capped at 192 KiB.
- Added pure host-tested admission and exponential-backoff policy covering no
  sink, invalid/oversized JPEG, queue full, retained-byte limit, acceptance,
  and saturated backoff. With neither authorized sink configured, no worker or
  queue is created and the copy path stays inactive.
- The BLE custom-model callback previously parsed, wrote NVS, delayed 1.5
  seconds, and restarted from the BTC callback context. Replaced it with a
  statically bounded one-job handoff to an application worker. The callback now
  validates pointers/length, copies at most 512 bytes, drops a duplicate while
  busy, notifies, and returns. Parsing, NVS commit, response submission, bounded
  delay, and safe reboot into the proven exclusive Wi-Fi boot run outside the
  BLE callback. Configuration values are no longer logged.
- Installed ESP-IDF 5.3.2 source confirms ESP32 SDMMC slot 1 uses CLK=14,
  CMD=15, D0=2, D1=4, D2=12, D3=13. The current camera consumes GPIO
  0,5,18,19,21-23,25-27,32,34-36,39, so the SD data pins do not overlap camera
  signals; GPIO4 is the known AI-Thinker flash-LED/shared SD D1 constraint.
  Therefore a future physical trial should begin with slot 1 in one-bit mode
  (CLK/CMD/D0 only). No pins were assigned and no SD success is claimed without
  an installed card and recording policy.
- Fresh verification passed: PlatformIO/ESP-IDF 5.3.2 build SUCCESS at
  85,316/327,680 bytes RAM (26.0%) and 1,605,672/2,031,616 bytes flash (79.0%);
  host CTest 1/1 passed with the new policy cases; `git diff --check -- .`
  passed. Physical upload and selected-image stability evidence follow.

Selected-image physical evidence:

- Normal PlatformIO upload to `/dev/ttyUSB0` completed successfully. The write
  map remained bootloader `0x1000`, partition table `0x8000`, OTA data
  `0xd000`, application `0x10000`; NVS `0x9000` was not written or erased.
  Physical boot independently confirmed the same partition offsets.
- Final flashed artifacts are `firmware.bin` 1,606,032 bytes SHA-256
  `fd0da485c3df88424026173924ca2ea5941d7e85e2dfb8cb689f6341df382922`,
  `firmware.elf` 14,710,996 bytes SHA-256
  `0c2025d5979c7decb2304b671e9cc1f81034bbc9145ed81b1286847ef06d06e6`,
  `bootloader.bin` 26,992 bytes SHA-256
  `f0d1924d1d603c8dd0eb134ebdd6fc608b9fab2940ae0c45eff1506a8c4e3b9c`,
  and `partitions.bin` 3,072 bytes SHA-256
  `34e04cbdd359dc4d3cfc3b0237762da1d3a0d8cf8aa729280eecfbaae9fb9ddb`.
- The bounded selected-image run reached 205.313 seconds and ended only when
  the host monitor was stopped. The first real frame was 11,974 bytes at
  640x480 JPEG. Final counters were 996 acquisitions, 996 returns, zero
  failures/outstanding/release errors/recovery, `ownership_ok=1`, and sampled
  real JPEG lengths of about 10.4-11.5 KiB. Windows stayed about 4.85-4.99 FPS.
- After BLE-ready, current total/internal heap stayed flat at
  4,149,164/80,783 bytes; observed minima were 4,139,280/71,491. Largest
  internal and DMA blocks stayed 69,632 bytes. PSRAM stayed 4,068,512 bytes
  free with a 4,063,232-byte largest block. Task count stayed 15.
- The new unpinned priority-5 `ble_config_worker` had a 4,748-byte stack HWM.
  The unpinned priority-4 camera runtime settled at 1,280 bytes. Camera/BT
  driver priorities and core-0 affinities remained unchanged. Only IDLE0 and
  IDLE1 were subscribed to the real five-second ESP-IDF task watchdog; no
  application task feeds it, and no watchdog/reset/panic occurred.
- Coordinator bits were stable at `0x205`: camera-ready, BLE-ready, and
  storage-ready. Five truthful transitions were recorded. Wi-Fi, portal,
  RTSP, SD, and web upload remained inactive. Across 996 submissions the
  disabled storage path performed zero copies, retained zero bytes, created no
  sink queues/workers, and recorded zero invalid/full/retained/allocation/sink
  drops. Two `NO-SOI` lines occurred only during BLE startup; no EV-EOF-OVF or
  public capture failure followed.

### 2026-07-16 — Final production fallback and explicit BLE reconfiguration

- The accepted production lifecycle is exclusive-radio operation: BLE is used
  for initial configuration, the committed NVS record is read back and
  validated, Mesh/Bluedroid/controller are shut down, BTDM memory is released,
  and only then is Wi-Fi started. If any bounded transition step fails, the
  application reboots into the already proven Wi-Fi-exclusive boot path.
- Continuous BLE availability after Wi-Fi connects is not claimed. An
  authenticated `POST /api/provisioning/ble-reboot` endpoint now sets a
  one-shot NVS boot flag and schedules a bounded restart outside the HTTP
  callback. On the next boot the flag is consumed and the node deliberately
  enters BLE-exclusive reconfiguration mode with Wi-Fi off. The companion
  `tools/provisioning_ble_reboot.py` prompts for the key without echo and does
  not place it in argv, the URL, files, or output.
- The final source built successfully with ESP-IDF 5.3.2 at 85,324/327,680
  bytes RAM (26.0%) and 1,610,900/2,031,616 bytes flash (79.3%). Host CTest
  passed 1/1, the provisioning helper passed byte-compilation, lint, and help
  checks, and `git diff --check -- .` passed.
- Final upload to `/dev/ttyUSB0` succeeded with the application at `0x10000`;
  NVS at `0x9000` was neither written nor erased. Final artifacts are
  `firmware.bin` 1,611,264 bytes SHA-256
  `798f224b8df27515ba0a302cc9b78286ad640c35dbf79dc108397798582d78f4`,
  `firmware.elf` 14,725,636 bytes SHA-256
  `b5bcc466525725bd5136977898d836bd72990c83ae47b3760a9bfe913e397807`,
  `bootloader.bin` 26,992 bytes SHA-256
  `9e0c25c62e6b31e2e3370dd0ac677ffe7177fb47c7b9ea5ec38881f423f00635`,
  and `partitions.bin` 3,072 bytes SHA-256
  `34e04cbdd359dc4d3cfc3b0237762da1d3a0d8cf8aa729280eecfbaae9fb9ddb`.
- The final normal-boot regression reached 33.203 seconds and stopped only at
  the bounded host-monitor limit. The first real VGA JPEG was 11,112 bytes;
  counters reached 151 acquired/151 returned with zero failure, outstanding,
  release error, or recovery. Camera rate was 4.90-4.99 FPS. Current/minimum
  internal heap was 80,755/71,463 bytes, BLE worker stack HWM was 4,748 bytes,
  and camera-runtime stack HWM was 1,288 bytes. The disabled pipeline retained
  zero copies and recorded zero drops. Two `NO-SOI` lines occurred only during
  BLE startup; there was no EV-EOF-OVF, panic, watchdog, reset, or public
  capture failure.
- This fresh run verifies the normal absent-flag `initial_bootstrap` path only.
  The BLE-to-Wi-Fi transition and authenticated one-shot endpoint are
  build/static verified, not physically invoked: legitimate provisioning and
  network values remain unavailable. SD writes remain unverified because card
  presence and recording policy are unknown. Web upload remains interface-only
  because no real API contract was supplied. Phase 02 therefore remains open.

### 2026-07-16 — Storage-policy abstraction completion

- Added a mock-free, host-testable SD/web policy layer. SD policy is explicitly
  disabled, continuous, periodic, or event-driven and requires a nonzero
  retention bound when enabled. It validates safe relative `.jpg` paths and
  rejects traversal, absolute paths, backslashes, and whitespace. Web policy
  requires an authentication reference, bounded 1-30 second timeout, positive
  interval, request size at most 192 KiB, response size at most 4 KiB, and a
  credential-free HTTP(S) URL. Both sinks use saturated exponential backoff.
- Added an NVS/runtime loading interface for every optional storage field. An
  absent policy defaults to both sinks disabled. An enabled policy fails closed
  unless all required fields validate; malformed input clears both returned
  structures and enables neither sink. No endpoint, credential, filename
  identity, card state, or success result is invented.
- Clean-first host compilation and CTest passed 1/1 with disabled, invalid,
  boundary, scheduling, path, authentication, URL, size, and backoff cases.
  ESP-IDF 5.3.2 build and physical upload passed. A fresh normal-mode run
  reached 151/151 exact framebuffer returns at 4.90-4.99 FPS with zero
  copy/drop activity while both sinks remained disabled. Actual SD I/O and web
  transport remain deliberately unimplemented/unverified until the user
  information gate opens.

### 2026-07-16 — Real SD_MMC worker and final secure-input gate

- Replaced the SD policy-only abstraction with real ESP-IDF 5.3.2
  `esp_vfs_fat_sdmmc_mount()` I/O. Installed ESP32 source confirms slot 1
  CLK14/CMD15/D0=2/D1=4/D2=12/D3=13; flash LED GPIO4 conflicts with D1.
  Production uses one-bit CLK/CMD/D0 at 10 MHz, pull-ups, disk-status checks,
  bounded mount retry, and `format_if_mount_failed=false`.
- Installed FatFS has `FF_FS_EXFAT=0`. Unsupported-filesystem `ESP_FAIL` is
  reported exactly, never formatted, and permanently stops the SD worker.
  Other media-init errors allow at most two bounded remount sequences.
- Added collision-safe 8.3 temp/final names, full write, `fflush`, `fsync`,
  close, rename, byte readback comparison, retention, free-space/full-card
  handling, and removal/I/O unmount. Event mode remains fail-closed without an
  event-source contract.
- Added authenticated `GET /api/storage/latest`. It rereads the most recent
  byte-verified file and sets `X-SmartHome-Storage-Readback: verified`.
  `snapshot_probe.py` requires that header and full independent Pillow decode.
- The camera producer always replaces one latest real JPEG PSRAM object.
  Snapshot/RTSP and enabled sink queues take independent references; the
  driver framebuffer is returned before any sink/network I/O. The unique
  retained cap is 1 MiB and sink queues remain depth two.
- Added explicit lifecycle states and validation. The camera task subscribes
  to the real five-second task watchdog, feeds it in bounded delay chunks, and
  exposes subscription/reset/error totals. SD startup is deferred until BLE
  memory has been released and the Wi-Fi driver initialization was attempted.
- Added `tools/provision_camera_nvs.py`: stable by-id verification, no-echo
  prompts, mode-0600 16 KiB image only in RAM-backed `/dev/shm`, visible
  `PROVISION` confirmation, and an NVS-only write at `0x9000`. No secret is
  accepted on argv. Non-secret one-shot flags route the next boot through real
  BLE readiness and the application commit worker before shutdown/release/
  Wi-Fi/storage instead of bypassing the production lifecycle.
- Fixed BLE worker job ownership through the complete commit/transition so a
  second callback cannot replace the active job. BLE init now waits at most
  three seconds for actual asynchronous Mesh readiness.
- Host validation passed: CTest 1/1, Python byte-compile/pyflakes/help,
  exact live/stored URL smoke checks, and `git diff --check -- .`.
- Final build SUCCESS: RAM 86,612/327,680 (26.4%), flash
  1,674,832/2,031,616 (82.4%). `firmware.bin` is 1,675,200 bytes, SHA-256
  `8f37fc1055d2d3b2f2801042ea879b8ab587473038a912876233d57d31a0b7ea`;
  `firmware.elf` is 15,351,628 bytes, SHA-256
  `d366827343288a7ead92ca4a8a04760e672f20ad1ba364149a90e567bf19169c`.
- Before final upload the CH340 by-id link resolved to `/dev/ttyUSB0`, udev
  reported `1a86:7523`, and no process owned it. Upload returned success. Boot
  confirmed NVS `0x9000`, application `0x10000`, and ELF prefix `d36682734`.
- Final unprovisioned physical run: first real 18,276-byte 640x480 JPEG; real
  BLE readiness passed. At 32.288 seconds capture reached 149/149 exact
  acquisitions/returns, zero failures/outstanding/release errors/recovery, and
  4.88-4.98 FPS. One `EV-EOF-OVF` and two `NO-SOI` lines occurred only during
  BLE startup with no public capture failure.
- Watchdog: 1 subscription, 296 resets, 0 errors. Coordinator invalid
  transitions: 0. Pipeline: 149 latest updates, zero invalid/queue/retained/
  allocation drops, 9,650/1,048,576 bytes retained. Internal heap was
  79,427 current/70,135 minimum; camera stack HWM 1,056 bytes; BLE worker HWM
  4,748 bytes. No panic, brownout, watchdog event, autonomous reset, or heap
  decline occurred.
- Runtime correctly reported `config_provisioned=0`, no IP/server, and zero SD
  counters. Without an authorized policy, the inserted card was not mounted,
  read, written, formatted, or erased.
- Verified boundary: build/host checks and unprovisioned local BLE-camera
  runtime are verified. Production commit/shutdown, Got-IP, portal, snapshot/
  RTSP/RGB decode, SD mount/write/readback/Pillow decode, reconnect/pressure,
  and web upload are blocked/unverified. Phase 03, the environment node,
  `/dev/ttyUSB1`, and cross-node validation were not started.
