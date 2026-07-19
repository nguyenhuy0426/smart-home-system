# Phase 01 Completion Report

## Result

Phase 01 is complete.

The final firmware was host-tested, built against the installed ESP-IDF 5.3.2
toolchain, physically uploaded to /dev/ttyUSB0, and observed on the real
ESP32-CAM. Fresh hardware evidence proves that the OV2640 captures and returns
real JPEG framebuffers before BLE startup and continues doing so while the node
has no Wi-Fi, no IP network, no complete provisioning record, and no configured
gateway.

The longest BLE-enabled run reached firmware uptime 192.861 seconds with 951
successful captures, zero capture failures, 951 application framebuffer
returns, zero outstanding buffers, stable heap, and no panic/reset/watchdog
output. The final reflashed image was then confirmed for another 102.501 seconds
with 501/501 captures and returns.

Phase 02 was not started.

## Scope preserved

- All work stayed inside /home/huynn/smart_home/node_camera.
- node_sensor_enviroment and node_rfid_finger_print were not inspected or
  modified.
- The partition table was not changed. The application remains in ota_0 at
  offset 0x10000.
- No Wi-Fi credentials, authentication keys, gateway addresses, or other
  secrets were invented or hardcoded.
- No AP mode or new network architecture was added.
- Snapshot and RTSP authentication/fail-closed behavior was not weakened.
- No fake frame, synthetic camera payload, or test camera source was added.
- The existing BLE company ID, vendor model ID, opcodes, and configuration
  message semantics were preserved.
- BLE Mesh remains limited to the existing provisioning/configuration role;
  no Phase 2 runtime Mesh feature was added.

## Exact root causes and corrections

| Finding | Root cause | Phase 01 correction |
|---|---|---|
| No real frame was acquired when unprovisioned | Camera initialization was local-first, but every application capture consumer lived behind the provisioned Wi-Fi/server branch | Added a local camera runtime before the provisioning/network branch; it performs a real synchronous acquire/return before BLE and then captures continuously without a network |
| BLE Mesh composition failed | The unused Configuration Client was placed in element 1, while installed ESP-IDF permits it only in the primary element | Removed the unused Configuration Client and second element; kept the Configuration Server and existing vendor server in the sole primary element |
| BLE error 4359 and invalid advertising queue followed | Internal Mesh init failed with -EINVAL, but public esp_ble_mesh_init returned ESP_OK; firmware immediately queued provisioning enable before settings/advertising initialization | Treat PROV_REGISTER_COMP_EVT as the authoritative init result and request provisioning enable only after its success |
| BLE readiness log was false-positive | Callback registration, asynchronous init completion, and provisioning-enable results were ignored | Check both callback registrations and immediate enable request; set ready only after a successful asynchronous completion; expose synchronized readiness/provisioned state |
| Five driver failures required reboot | Capture marked the camera not ready without any safe runtime recovery | Added bounded 500-8000 ms backoff and mutex-protected deinit/reinit; recovery cannot run while any caller owns a framebuffer |
| Ownership/heap/FPS were unobservable | Capture abstraction had no cumulative telemetry | Added capture, failure, framebuffer get/return, outstanding, invalid-release, init/recovery, FPS, format, size, heap, task, reset, BLE, Wi-Fi, provisioning, and gateway-state diagnostics |
| Clock defaults disagreed with effective/runtime configuration | sdkconfig.defaults requested 240 MHz while tracked effective configuration and Phase 00 hardware ran at 160 MHz | Aligned sdkconfig.defaults to the preserved, physically verified 160 MHz setting |

Decimal 4359 is 0x1107, ESP_ERR_NVS_INVALID_HANDLE. It is the secondary
settings failure after invalid composition, not the Configuration Client
placement error itself.

## Camera local-first architecture

    app_main on CPU0
      -> initialize/load NVS
      -> camera_capture_init regardless of NVS/network/gateway
      -> camera_runtime_start regardless of NVS/network/gateway
           -> synchronous real acquire/copy metadata/return
           -> unpinned local runtime task
                -> acquire real driver framebuffer
                -> validate actual format, dimensions, length, SOI and EOI
                -> copy metadata only
                -> return the same framebuffer before logging or delay
                -> bounded cadence, diagnostics, and recovery backoff
      -> if complete configuration:
           start Wi-Fi and later authenticated camera services
         else:
           initialize provisioning-only BLE Mesh
           local camera task continues independently

The runtime task has a 4096-byte stack, priority 4, no core pinning, a 200 ms
successful-capture cadence, a 10-second diagnostic window, and exponential
failure/recovery delay bounded at 500-8000 ms. No existing task priority or
affinity was changed.

No framebuffer pointer or image data is queued by the local runtime. No image is
copied or retained. Only length, dimensions, format, and validation booleans are
copied before the framebuffer is returned.

## Physical frame acquisition evidence

| Physical trial | BLE state | First real frame | Final public capture result | FPS | Ownership |
|---|---|---|---|---|---|
| Primary final-source run | Corrected BLE enabled/ready | 16,734 bytes, 640x480, JPEG enum 4, marker checks valid | 951 success, 0 failure at 192.861 s | 4.98-4.99 | 951 acquired / 951 returned / 0 outstanding |
| Temporary A/B comparison | BLE intentionally skipped for comparison only | 16,416 bytes, 640x480, JPEG enum 4, marker checks valid | 251 success, 0 failure at 52.054 s | 4.98-4.99 | 251 acquired / 251 returned / 0 outstanding |
| Final reflashed confirmation | Corrected BLE restored and ready | 16,205 bytes, 640x480, JPEG enum 4, marker checks valid | 501 success, 0 failure at 102.501 s | 4.98-4.99 | 501 acquired / 501 returned / 0 outstanding |

Every periodic frame sample had a positive real length and actual driver
metadata reporting 640x480 PIXFORMAT_JPEG. The steady-state frame lengths varied
with the real scene, generally around 9.5-9.7 KiB. JPEG validity here means the
camera framebuffer reported JPEG format, nonzero dimensions, bounded length,
and valid SOI/EOI markers. It is not a claim that a separate decoder decoded
every frame.

## Framebuffer ownership evidence

The capture abstraction is the only application code that calls
esp_camera_fb_get and esp_camera_fb_return.

- Every non-null driver get increments framebuffer_acquire_count.
- A rejected framebuffer is returned internally before acquire reports failure.
- A successful acquire retains the serialization mutex and transfers one lease
  to the caller.
- camera_capture_release returns that same driver pointer, clears the public
  frame handle, increments framebuffer_return_count, and releases the mutex.
- A repeated/empty release is ignored safely and increments release_error_count.
- Recovery must acquire the same mutex before driver deinitialization, proving
  that it cannot free driver queues or framebuffers while a public lease exists.
- Outstanding count is guarded against counter underflow.
- ownership_ok requires returns not to exceed acquisitions, outstanding not to
  exceed one, and zero invalid-release attempts.

The primary run ended at 951/951/0 with release_errors=0 and ownership_ok=1.
The final confirmation ended at 501/501/0 with the same invariant. No capture
failure, recovery, double return, use-after-return, application queue overflow,
or framebuffer starvation was observed.

The existing snapshot and RTSP consumers were rechecked: each successful
acquire still has one unconditional release. Their network-hold duration and
slow-client behavior remain Phase 02 concerns.

## FPS, heap, stack, and runtime stability

Primary BLE-enabled run after startup:

- Current total heap: 4,164,144 bytes at every sampled interval.
- Minimum total heap: 4,154,808 bytes.
- Current internal heap: 97,503 bytes at every sampled interval.
- Minimum internal heap: 88,079 bytes.
- Runtime task stack high-water: settled from 2,000 to 1,824 bytes.
- Capture rate: 50 successes per approximately 10.04 seconds, 4.98-4.99 FPS.
- Capture failures: 0.
- Recovery attempts: 0.
- Invalid releases: 0.
- Panic/abort/brownout/reset loop/watchdog output: none.

The final 102.501-second confirmation reproduced the same heap values and FPS,
with 501/501 ownership and no failure. Minimum heap is monotonic by definition;
the relevant leak check is that current total and internal heap remained flat
after BLE initialization.

Reset diagnostics reported POWERON_RESET on the intentional post-upload boots.
The local task logged its actual running core and stack margin. Existing
watchdog configuration was preserved; the task yields on every loop and no
application watchdog subscription/feed loop was invented.

## BLE Mesh findings and fix

The installed ESP-IDF 5.3.2 implementation was used as source of truth.

Original failure chain:

1. Configuration Client in the second element caused internal cfg_cli_init to
   return -EINVAL.
2. esp_ble_mesh_init still returned ESP_OK; the actual failure arrived later in
   PROV_REGISTER_COMP_EVT.
3. Firmware ignored that completion and immediately requested provisioning.
4. Because Mesh settings/advertising initialization had aborted, role storage
   used an invalid NVS handle: ESP_ERR_NVS_INVALID_HANDLE, decimal 4359.
5. The advertising queue was also uninitialized, producing Invalid adv queue.

Final behavior:

- One primary element contains the required Configuration Server and existing
  vendor server.
- The unused Configuration Client is absent.
- Provisioning and custom-model callback registration returns are checked.
- PROV_REGISTER_COMP_EVT gates provisioning enable.
- The immediate provisioning-enable request is checked.
- NODE_PROV_ENABLE_COMP_EVT controls the ready state.
- BLE ready/provisioned state is synchronized across callback and diagnostic
  tasks.
- The physical node reported composition ready, provisioning enable queued,
  provisioning enabled, and its real device UUID.
- The old placement error, error 4359, and Invalid adv queue did not recur.
- Local capture succeeded before, during, and after BLE initialization.

No actual external provisioning transaction, configuration message, NVS save,
or post-provision restart was performed, so those remain unverified.

## BLE-startup camera-driver warning

Both BLE-enabled final-source boots emitted one visible EV-EOF-OVF warning line
and two NO-SOI lines during Bluetooth/Mesh startup. The temporary BLE-disabled
comparison emitted none, which correlates the bounded warning interval with BLE
startup and rules out a general ongoing sensor or framebuffer-return fault.

Driver source stops the affected capture and returns to idle; malformed SOI
frames are rejected before they can reach the public framebuffer consumer, and
a later VSYNC restarts capture. The warning is throttled after the first line,
so the serial log cannot prove an exact ISR-overflow event count.

This remains recorded as a BLE-startup-correlated, driver-contained frame
discard/resynchronization, not as eliminated or literally harmless. It did not
cause any public capture failure, FPS collapse, recovery, ownership error, heap
drift, or post-BLE recurrence visible in the 192.861-second run.

No priority, queue-length, or affinity change was retained:

- The JPEG event queue is tied to the driver's fixed DMA ring; enlarging it
  independently could retain stale EOF events.
- A startup delay would only shift the same BLE burst; a valid frame already
  preceded BLE in both enabled runs.
- Moving only cam_task to core 1 would leave the ISR on the initialization core
  and introduce cross-core queue wakeups without an observed public failure.
- Moving Bluetooth tasks is broader and would affect future coexistence.

Escalate to a physically tested CONFIG_CAMERA_CORE1 A/B only if the warning
recurs after BLE-ready, appears under Phase 02 radio load, or coincides with a
public capture failure, FPS collapse, ownership drift, or heap instability.

## Exact build, upload, and serial results

Final host verification:

    cmake -S test -B test/build
    cmake --build test/build --clean-first
    ctest --test-dir test/build --output-on-failure

Result: 1/1 tests passed, 0 failed.

Final firmware build:

    ~/.platformio/penv/bin/pio run

Result:

- PlatformIO SUCCESS.
- RAM: 83,244 / 327,680 bytes, 25.4%.
- Flash: 1,568,384 / 2,031,616 bytes, 77.2%.
- firmware.bin: 1,568,752 bytes.
- firmware.elf: 14,484,556 bytes.
- bootloader.bin: 26,992 bytes.
- partitions.bin: 3,072 bytes.
- firmware.bin SHA-256:
  fec564550b125f370f14a93794e685740cda821ecfa1dfcb4dfe426e9bbdcfe7

Final physical upload:

    ~/.platformio/penv/bin/pio run -t upload --upload-port /dev/ttyUSB0

esptool 4.8.5 identified ESP32-D0WDQ6-V3 revision 3.0, a 40 MHz crystal, and
4 MB flash. Every write reported Hash of data verified:

- 26,992-byte bootloader at 0x1000.
- 3,072-byte partition table at 0x8000.
- 8,192-byte OTA data image at 0xd000.
- 1,568,752-byte application at 0x10000.
- NVS at 0x9000 was not written.
- Upload ended with PlatformIO SUCCESS and hard reset via RTS.

The verified by-id link was:

    /dev/serial/by-id/usb-1a86_USB_Serial-if00-port0 -> /dev/ttyUSB0

It is a generic CH340 identifier, so it was resolved immediately before use.

Bounded serial monitoring used PlatformIO at 115200 baud with DTR and RTS
inactive. Fresh boots were POWERON_RESET / SPI_FAST_FLASH_BOOT and loaded the
application from 0x10000. The host-side timeout ended each observation; the
firmware did not stop or reset.

## Files changed

Application and public interfaces:

- include/ble_mesh_handler.h
- include/camera_capture.h
- include/camera_runtime.h (new)
- src/ble_mesh_handler.c
- src/camera_capture.c
- src/camera_runtime.c (new)
- src/main.c
- src/CMakeLists.txt
- sdkconfig.defaults

Reports:

- watch_dog/RUNTIME_DEBUG_REPORT.md
- docs/node_camera_phases/PHASE_01_COMPLETION_REPORT.md
- watch_dog/PHASE_01_COMPLETION_REPORT.md

No partition file, third-party camera driver, server/authentication source, or
file outside node_camera was modified.

## Verification classification

Runtime-verified on physical hardware:

- Final image upload and boot from 0x10000.
- OV2640 detection at SCCB 0x30.
- Two 61,440-byte PSRAM framebuffers.
- Real pre-BLE and repeated post-BLE 640x480 JPEG acquisition.
- Marker/metadata-level JPEG validity.
- 4.98-4.99 FPS.
- Exact application get/return equality and zero outstanding frames.
- Stable current total/internal heap over bounded active runs.
- Corrected BLE composition and provisioning-enable readiness.
- Capture with no Wi-Fi, IP network, provisioning record, or gateway.
- No panic/reset loop/watchdog failure in the bounded runs.

Test-verified:

- Existing camera protocol/provisioning parser host suite: 1/1 pass.
- No mocked camera test is presented as hardware ownership evidence.

Build-verified:

- All Phase 01 source compiles against installed ESP-IDF 5.3.2.
- Final firmware size fits the unchanged ota_0 partition.
- The selected heap/reset/task/BLE APIs exist in the installed framework.

Still unverified:

- Full JPEG decoding by an independent decoder.
- Triggering the five-failure recovery path on hardware.
- An actual BLE provisioning/configuration/NVS/restart exchange.
- Wi-Fi association or reconnect.
- Gateway reachability; no gateway runtime client exists in this firmware.
- Authenticated snapshot response.
- RTSP negotiation, RTP delivery, and decoded stream.
- Network loss/recovery, slow clients, concurrent clients, and socket pressure.
- Stability beyond the bounded 192.861-second active-capture run.
- Whether the BLE-correlated driver warning recurs under Phase 02 radio/network
  load.

## Exact instructions for Phase 02

1. Read this report and watch_dog/RUNTIME_DEBUG_REPORT.md completely. Continue
   from the exact final Phase 01 tree and do not repeat Phase 00/01 audits.
2. Preserve the local camera runtime before every provisioning/network branch.
   A Wi-Fi, gateway, snapshot, or RTSP failure must never stop local acquisition.
3. Require a real IP network for snapshot/RTSP. Do not invent AP mode, hardcode
   credentials, or conflate no gateway with no network.
4. Provision legitimate configuration through the existing secure workflow or
   an authorized NVS image. Never put credentials/auth keys in source or logs.
5. Fix the already-audited Wi-Fi retry lost-event race and replace indefinite
   first-IP/server waits with bounded, observable retry/restart behavior before
   making network-runtime claims.
6. Start authenticated snapshot and RTSP only after a real Got-IP event.
   Preserve fail-closed authentication and do not expose an unauthenticated
   camera endpoint.
7. Exercise a real authenticated snapshot and independently decode the returned
   JPEG. Keep exact acquire/return telemetry enabled.
8. Exercise RTSP OPTIONS, DESCRIBE, SETUP, PLAY, RTP/JPEG decode, TEARDOWN, and
   client disconnect on the physical node. Do not treat protocol host tests as
   streaming proof.
9. Rework or bound framebuffer hold time across HTTP/RTP sends if physical
   slow-client evidence shows the local runtime is delayed. Never return a frame
   before a network consumer has finished using it, and never retain it without
   a bound.
10. Track FPS, frame size/format, framebuffer outstanding count, current/minimum
    heap, task stack, socket use, disconnects, retries, and watchdog/reset state
    during network startup, steady streaming, network loss, and reconnect.
11. Respect the effective ten-socket limit and test the configured RTSP client
    bound plus HTTP use. Verify all TCP/UDP sockets and client slots are released.
12. Watch specifically for EV-EOF-OVF/NO-SOI after BLE-ready or under Wi-Fi/RTSP
    load. Only then consider a physically controlled CONFIG_CAMERA_CORE1 A/B;
    do not change priority/affinity speculatively.
13. Build, upload to the verified physical port, collect fresh bounded serial and
    client-side decode evidence, write the Phase 02 runtime/completion reports,
    and stop before the next phase.

Phase 01 stops here.

