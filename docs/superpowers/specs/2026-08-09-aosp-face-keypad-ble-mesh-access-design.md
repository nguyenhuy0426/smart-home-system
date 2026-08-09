# AOSP Face, Keypad, and BLE Mesh Access Design

Date: 2026-08-09  
Status: approved in conversation; awaiting written-spec review  
Targets: `SmartHomeSystem`, `node_rfid_finger_print`, Raspberry Pi 4 AOSP Android 15, ESP32-S3

## 1. Purpose

Extend the smart-home access system with four independent local credentials—face, keypad PIN, RFID, and fingerprint—without making local door operation depend on Wi-Fi or cloud availability.

The Raspberry Pi 4 runs the privileged AOSP `SmartHomeSystem` app and an OV5647 CSI camera. The ESP32-S3 in `node_rfid_finger_print` remains the sole relay owner. A 12-pad MPR121 keypad connects to that ESP32-S3 over I2C. BLE Mesh is the primary offline transport between the app and the access node. HTTP remains optional telemetry only.

The design preserves these invariants:

- only the ESP32-S3 relay owner writes the relay GPIO;
- local PIN, RFID, and fingerprint authorization continue without Wi-Fi, cloud, camera, or Android availability;
- a failure in any optional subsystem cannot grant access;
- no raw PIN, RFID UID, fingerprint template, face frame, face embedding, or private key is logged or transmitted;
- build or unit-test success is not reported as physical unlock proof.

## 2. Scope and non-goals

### In scope

- shared ESP32-S3 I2C bus for SSD1306 and MPR121;
- keypad parsing, PIN storage, rate limiting, master-PIN administration, and physical recovery;
- RFID and fingerprint enrollment initiated by authenticated keypad commands;
- BLE Mesh provisioning, proxy connection, vendor messages, and offline camera wake;
- Camera2 preview and the approved lightweight face-recognition pipeline;
- RGB presentation-attack detection, randomized head-turn challenge, temporal consensus, and signed Face Assertions;
- relay-owner integration, host tests, AOSP/ESP builds, device tests, and flashing `node_rfid_finger_print` to the verified `/dev/ttyACM0` target;
- a portable `SmartHomeSystem` directory that builds under `packages/apps` with Soong only.

### Non-goals

- claiming Apple Face ID, Android biometric Class 3, or equivalent depth-sensor security from a single RGB OV5647 camera;
- implementing an Android biometric HAL or replacing the platform lock screen;
- making cloud or HTTP part of the local unlock decision;
- exporting fingerprint templates from the TM1026M;
- silently accepting undocumented TM1026M ACK values;
- using Gradle or downloading Maven dependencies during the AOSP build.

## 3. Existing grounding

- The Raspberry Pi 4 BSP packages `com.android.hardware.camera.libcamera` and copies a libcamera HAL configuration containing `/base/soc/i2c0mux/i2c@1/ov5647@36`.
- `SmartHomeSystem` is a privileged platform-signed Soong app and already imports ONNX Runtime.
- `SmartHomeGatewayService` already owns long-lived gateway state and receives authenticated LAN telemetry.
- `BleMeshService` currently scans for PB-GATT but explicitly does not implement a Mesh provisioner; it must be replaced, not treated as working provisioning.
- `node_rfid_finger_print` already exposes Espressif company ID `0x02E5`, vendor server model `0x0001`, configuration opcode `0x01`, status opcode `0x02`, PB-ADV/PB-GATT, and a Configuration Server with GATT Proxy enabled.
- The ESP32-S3 relay owner is fail-safe and GPIO4 is not written directly by reader/network tasks.
- The TM1026M code contains a bounded three-stage `3C3R` enrollment sequencer, but successful enrollment and match semantics still require physical proof on the connected module.

## 4. System architecture

```text
MPR121 keypad -- shared I2C --> ESP32-S3 access node
                                     |
                          local PIN/RFID/fingerprint
                                     |
                                relay owner
                                     ^
                                     |
                              BLE Mesh vendor model
                                     |
                          SmartHomeSystem provisioner
                                     |
                    Camera2 -> YuNet/tracker/SFace/PAD
                                     |
                         signed Face Assertion
```

The ESP32-S3 is authoritative for relay state, PIN verification, RFID authorization, fingerprint authorization, brute-force policy, and Face Assertion verification. Android is authoritative for camera lifecycle, face templates, face inference, active challenge UI, and Face Assertion signing.

The implementation is divided into focused components:

### ESP32-S3

- `access_i2c_bus`: creates and owns one ESP-IDF master bus; supplies device handles to OLED and MPR121.
- `mpr121_keypad`: initializes the sensor, handles IRQ-deferred reads, maps electrodes to keys, rejects invalid touch patterns, and emits redacted key events.
- `keypad_session`: parses framed input and implements user/admin state machines without accessing hardware drivers.
- `pin_store`: owns salted PIN verifiers, lockout counters, one-use visitor PIN state, and zeroization.
- `admin_policy`: gates every administrative command behind master-PIN verification and physical recovery rules.
- `fingerprint_enrollment`: runs coverage-guided grouped enrollment through the exclusive TM1026M UART owner.
- `access_mesh_transport`: publishes bounded vendor events, receives challenges/assertions, and exposes no relay API.
- existing access-control/relay queues: remain the only route to the relay owner.

### Android

- `MeshProvisionerService`: replaces the scan-only behavior and owns provisioning, proxy GATT, network database, reconnection, and vendor PDUs.
- `CameraAccessController`: owns the only Camera2 device/session and camera lifecycle state machine.
- `FacePipeline`: schedules detection, tracking, quality, recognition, PAD, challenge, and temporal consensus.
- `FaceCredentialRepository`: stores encrypted templates and enrollment metadata in app-private storage.
- `FaceAssertionSigner`: holds the P-256 private key in Android Keystore and emits fixed-format assertions.
- Compose camera card and enrollment screens: render preview/state only and never own the camera.

## 5. Hardware wiring and I2C ownership

The MPR121 board is powered only from 3.3 V:

| MPR121 | ESP32-S3 | Notes |
|---|---:|---|
| VCC | 3V3 | Never connect to 5 V |
| GND | GND | Common ground |
| SDA | GPIO8 | Shared with SSD1306 |
| SCL | GPIO9 | Shared with SSD1306 |
| IRQ | GPIO6 | Active-low input; ISR performs no I2C |

The expected MPR121 address is `0x5A`; OLED probing remains restricted to `0x3C` and `0x3D`. The bus runs no faster than 400 kHz. External pull-ups and actual voltage levels must be inspected before power-up; internal pull-ups are not treated as a substitute for a sound board-level bus.

`display_ssd1306` must stop creating its own bus. `access_i2c_bus` creates the bus before UI/keypad tasks and provides independently registered device handles. ESP-IDF bus serialization protects transactions. An IRQ ISR sends a task notification only; `keypad_task` reads touch-status registers and clears the interrupt in task context.

The physical pad-to-character mapping is an explicit table verified by pressing all twelve pads. Printed electrode numbers are not assumed to match the requested layout:

```text
1 2 3
4 5 6
7 8 9
* 0 #
```

The keypad requires one stable key-down followed by release. Simultaneous electrodes, rollover, a stuck pad, repeated IRQ without release, or an I2C error produces no character.

## 6. Keypad input protocol

- `*` clears prior input and starts a new framed token.
- digits append to a bounded 12-digit buffer.
- `#` submits the token.
- a 15-second inter-key timeout clears the session.
- extra input beyond the bound clears and denies the session.
- OLED renders one bullet per digit, never the digit itself.
- a valid first key-down publishes one `KEYPAD_ACTIVITY` event for the session; subsequent digits are never sent over Mesh.

A submitted token of 6–12 digits is tested as a door PIN. Reserved three-digit tokens select administrative functions and therefore cannot collide with a valid door PIN.

## 7. PIN and administration policy

### Master PIN bootstrap

The master PIN is 8–12 digits and has no compiled or factory default. When no valid master verifier exists, holding the external GPIO5 administration button continuously for eight seconds opens a bounded setup session. The administrator enters the same new master PIN twice. Any mismatch, timeout, reset, malformed NVS state, or write-verification failure leaves administration unavailable and the relay OFF.

GPIO5 no longer directly starts fingerprint enrollment. Short presses do nothing security-sensitive.

### Physical recovery

If the master PIN is lost, hold GPIO5 and BOOT/GPIO0 together for 15 seconds during startup. This clears only the master-PIN verifier, door-PIN verifier, one-use visitor PIN, and their lockout state. RFID and fingerprint allowlists remain. Recovery is logged without secrets, relay output is forced OFF, and a new physical master-PIN bootstrap is required.

### Storage

Each PIN verifier uses an independent random salt and a bounded HMAC-SHA256-based KDF calibrated on the ESP32-S3. The implementation target is 200–400 ms per verification with a documented minimum work factor. The verifier and salt are stored in NVS; plaintext exists only in bounded RAM during entry and is explicitly cleared after use. Production provisioning must enable NVS encryption/flash encryption. A corrupt or partial record denies authorization and is never auto-reset.

### Rate limiting

- Five wrong door-PIN attempts lock only door-PIN authorization for 60 seconds. Repeated lockouts double to a maximum of 15 minutes.
- Five wrong master-PIN attempts lock administrative commands for five minutes.
- Lockout generation is persisted so reboot cannot immediately clear the penalty; after reboot a locked method serves at least its current cooldown from boot.
- RFID, fingerprint, face, and emergency forced-lock behavior remain available while PIN is rate-limited.
- Error messages do not distinguish nonexistent commands, wrong PINs, or malformed input to an unauthenticated user.

### Administrative command table

All commands first require the current master PIN unless the device is in the physical first-time bootstrap state.

| Token | Action |
|---|---|
| `*000#` | Open one bounded RFID enrollment transaction |
| `*001#` | Start coverage-guided fingerprint enrollment |
| `*002#` | Send an authenticated face-enrollment request to SmartHomeSystem |
| `*003#` | Replace the door PIN after double entry |
| `*004#` | Replace the master PIN after double entry |
| `*005#` | Delete the next presented RFID or complete fingerprint group |
| `*006#` | Create a visitor PIN that is erased after one successful use |
| `*007#` | Toggle door-PIN authorization without deleting its verifier |
| `*008#` | Show bounded local health and credential counts |
| `*009#` | Force relay OFF and cancel pending unlock work |

After a command token, every requested secret is entered as its own `*<digits>#` frame. Commands `003`, `004`, and `006` require the new PIN twice and commit only if both frames match. Commands `000` and `005` open a 30-second presentation window. Command `002` emits one face-enrollment authorization valid for one Android enrollment session and at most 60 seconds. Any `*`, timeout, invalid touch pattern, or transition away from the expected state cancels the active command and clears its buffers.

Enrollment never directly activates the relay. Writes are committed, reloaded, and verified before a new credential can authorize.

## 8. Fingerprint enrollment coverage

TM1026M exposes three enrollment stages per template. The firmware therefore uses up to two page IDs grouped as one logical fingerprint principal:

1. Template A captures center, left edge, and right edge.
2. Template B captures upper pad, lower pad, and a slightly rotated center.
3. Post-enrollment verification requires two more successful presentations: outer edge and inner center.

This is six enrollment interactions plus two verification interactions; it does not claim one eight-image template.

The TM1026M UART owner serializes the complete operation and requires finger removal between stages. Every transaction has bounded touch, communication, and removal timeouts. The relay is forced OFF throughout.

Both page IDs are stored as HMAC identifiers in one group. Deleting either presented member deletes the group from the module and credential store. If the second template is reported as duplicate, the OLED offers an explicit `#` acceptance of the verified three-stage Template A or `*` rollback. Communication, count verification, NVS verification, or post-enrollment recognition failure rolls back all newly created state. A failed rollback is reported as a partial-enrollment fault and the affected IDs remain non-authorizing.

No new ACK semantic is accepted merely because it looks successful. Runtime enablement requires serial evidence for enrollment, count change, same-finger recognition after reboot, different-finger rejection, group deletion, and rollback behavior on the connected module.

## 9. BLE Mesh architecture

BLE Mesh is required for offline keypad wake, face-enrollment requests, challenge exchange, Face Assertions, and access results. HTTP is not in these decision paths.

SmartHomeSystem integrates Nordic Android nRF Mesh Library `3.4.0` as pinned, locally vendored artifacts. The artifacts, transitive dependencies, licenses, source/version manifest, and SHA-256 checksums live inside the portable app directory and are imported with Soong `android_library_import` modules. AOSP builds perform no Gradle or network resolution.

`MeshProvisionerService` performs PB-GATT provisioning, creates NetKey/AppKey material on-device, assigns unicast addresses, binds the AppKey to the ESP32 vendor server model, configures publication/subscription, and maintains a GATT Proxy connection while Android is running. Mesh material is stored only in encrypted app-private storage with an Android Keystore wrapping key. Import/export and cloud synchronization of the Mesh database are disabled.

The ESP32 composition keeps GATT Proxy enabled. Its current opcodes remain compatible:

| Opcode byte, CID `0x02E5` | Meaning |
|---:|---|
| `0x01` | existing bounded configuration request |
| `0x02` | existing status response |
| `0x03` | keypad activity |
| `0x04` | access status |
| `0x05` | face challenge request |
| `0x06` | face challenge response |
| `0x07` | signed Face Assertion |
| `0x08` | Face Assertion result |
| `0x09` | face enrollment request/result envelope |

Every payload begins with protocol version `1` and has a strict maximum length. Unknown versions, opcodes, lengths, flags, addresses, or key indexes are rejected. Mesh NetKey/AppKey encryption, sequence numbers, and replay protection are mandatory. Application-level event IDs additionally deduplicate retransmissions.

`KEYPAD_ACTIVITY` contains only version, boot identifier, monotonic sequence, and flags; it never contains a key value or input length. One event is published per keypad session. A short, bounded retransmit policy improves wake reliability without flooding. Wi-Fi loss has no effect on this path.

The app must not report a successful provisioning operation until node composition is read, the vendor model is AppKey-bound, proxy notification/write exchange succeeds, and a signed round-trip status PDU is observed.

## 10. Camera lifecycle and UI

The OV5647 is accessed through the BSP's libcamera Camera HAL and standard Camera2 APIs. SmartHomeSystem does not add a custom camera HAL.

`CameraAccessController` is the sole Camera2 owner. A camera session has two outputs:

- a 640x480 preview `Surface` displayed in a small 4:3 Home card;
- a bounded YUV `ImageReader` branch that coalesces to the latest frame for inference.

When Home is visible, preview is live. Leaving Home or turning the screen off closes the camera device/session and releases images. A BLE Mesh `KEYPAD_ACTIVITY` acquires only a short wake lock, wakes the display, returns to Home, and opens Camera2. A wake-originated session closes after 30 seconds without a grant or continued user interaction. If the ESP32 reports a local PIN/RFID/fingerprint grant first, face work is cancelled, success is shown for three seconds, and normal screen timeout resumes.

The Home card displays the preview, face box, and exactly one state: finding face, hold still, checking liveness, turn left/right, granted, denied, or camera error. Tapping the card opens a full diagnostic/enrollment view. UI surfaces never own inference sessions and no raw frame is written to storage.

## 11. Face pipeline

The runtime state machine is:

```text
CLOSED -> WAKING -> PREVIEW -> FACE_PRESENCE -> IDENTITY_CANDIDATE
       -> PAD_SAMPLING -> HEAD_TURN -> CONSENSUS -> ASSERTION -> RESULT
```

The approved scheduler is:

1. YuNet receives a 160x120 downsample at a measured 10–15 FPS.
2. A CPU tracker maintains identity continuity and runs blur, brightness, face-size, occlusion, and pose quality gates.
3. SFace runs only for a sufficiently good aligned crop.
4. PAD runs only after an identity candidate crosses the recognition candidate threshold.
5. Three to five PAD samples are collected over 0.6–1.2 seconds.
6. A randomized left/right head-turn challenge is evaluated with the five landmarks and track continuity.
7. Temporal consensus requires the same track and identity across the configured window.
8. A Face Assertion is emitted only after every production gate passes.

Frames are processed serially through a latest-frame scheduler; queues do not grow. ONNX Runtime sessions use explicit thread limits and do not run heavy models concurrently. YuNet stays resident while the camera is open. SFace and PAD load lazily and may remain warm for a bounded idle interval. All model files carry a source/version manifest and SHA-256; an integrity or tensor-contract mismatch disables face unlock.

Face embeddings and enrollment metadata are encrypted at rest with an Android Keystore wrapping key. Enrollment requires a previously authenticated `*002#` request and an interactive multi-pose capture. Templates are model-version-bound; a different embedding model cannot silently consume old templates.

## 12. PAD selection gate

Two RGB PAD candidates are evaluated through one `PadEngine` interface:

- MiniFASNetV2 with 80x80 input, reproduced from an upstream checkpoint through a checked-in export recipe;
- Open Model Zoo `anti-spoof-mn3`, a MobileNetV3 model with 128x128 input, 0.15 GFLOPs, and 3.02 million parameters.

No downloaded community conversion is trusted without reproducing outputs against its upstream checkpoint. FP32 and, where numerically acceptable, INT8 ONNX variants are benchmarked with the same crop contract.

The production default is selected only after Raspberry Pi 4 measurement and local OV5647 evaluation against real faces, printed photos, and phone-screen replay under representative lighting. The selected model must satisfy model integrity, bounded latency/memory, stable preprocessing, and a documented threshold/temporal policy. Until it passes, PAD status is non-production and face unlock cannot create an assertion.

RGB PAD plus head motion reduces simple print and phone-image attacks but is not equivalent to active depth/IR sensing and is not represented as such in the UI or documentation.

## 13. Face Assertion protocol

SmartHomeSystem creates an ECDSA P-256 signing key in Android Keystore. The uncompressed public key is written once to encrypted ESP32 NVS during an authenticated provisioning ceremony. Replacing it requires the physical recovery path plus master-PIN authorization; a Mesh command alone cannot overwrite it.

Before signing, Android requests a challenge. ESP32 generates a cryptographically random 16-byte nonce, binds it to a request ID and target node, and keeps it for at most ten seconds. Only one assertion may consume it.

The signed body is a fixed, big-endian, versioned binary structure containing:

- protocol version and key ID;
- 16-byte assertion ID;
- 16-byte ESP32 challenge nonce;
- the first 16 bytes of SHA-256 over the internal subject UUID and a domain separator;
- identity score in integer parts-per-million;
- PAD score in integer parts-per-million;
- PAD sample count;
- challenge direction and result;
- consensus flags.

The P-256 signature is fixed-width raw `r || s`. Total message size is bounded to fit the configured segmented Mesh capacity. Android and ESP32 share golden vectors for canonical encoding and signature verification.

ESP32 rejects an assertion for an unknown key/version, malformed length, non-canonical high-S signature, signature failure, wrong or expired nonce, consumed nonce, duplicate assertion ID, score/sample/consensus below local policy, or unavailable credential store. A valid assertion is converted to the same credential-event queue used by local readers; it never writes the relay directly.

## 14. Failure behavior

| Failure | Required behavior |
|---|---|
| MPR121 absent or I2C fault | keypad unavailable; OLED/RFID/fingerprint/relay continue |
| OLED absent | keypad and access continue; status remains in redacted logs |
| BLE Mesh unavailable | local PIN/RFID/fingerprint continue; camera is not remotely awakened |
| Camera/HAL unavailable | face denied; local methods continue |
| Model/PAD/landmark failure | no Face Assertion |
| Mesh/PIN/NVS corruption | affected method denied; no automatic reset |
| Android/app crash | camera closes; no relay command |
| Assertion error/replay | denied and counted; relay remains OFF |
| Concurrent valid grants | relay owner coalesces idempotently |
| Enrollment failure | rollback or explicit non-authorizing partial-fault state |

Watchdogs cover the new keypad and Mesh worker tasks. Resource allocation failure is logged and isolated. No recovery loop may starve the existing access/UI, reader, or relay tasks.

## 15. Verification strategy

### Firmware host tests

- MPR121 initialization/register contract, IRQ deferral, debounce, release, stuck-key and multi-touch rejection;
- all twelve electrode mappings;
- parser framing, timeout, overflow, cancellation, and reserved commands;
- PIN verifier, double entry, rate limiting, persisted generation, and zeroization;
- GPIO5 bootstrap and GPIO5+GPIO0 recovery policy;
- RFID enrollment gating;
- fingerprint group creation, duplicate downgrade confirmation, deletion, rollback, and partial-fault denial;
- vendor opcode encoding/decoding, version/length rejection, deduplication, challenge lifetime, and assertion vectors;
- every error path leaves the relay owner OFF.

### Android/JVM tests

- Mesh network database protection and vendor PDU codecs;
- provisioning/configuration state transitions and proxy reconnect backoff;
- keypad wake deduplication and camera lifecycle transitions;
- latest-frame scheduling, tracker continuity, quality gates, temporal consensus, and randomized challenge;
- model manifest/SHA/tensor contracts and golden preprocessing outputs;
- deterministic Face Assertion encoding/signing and cross-language verification vectors;
- lifecycle cancellation, image closure, timeout, and denial behavior.

### Build verification

- build all firmware host tests and the ESP-IDF/PlatformIO image from a clean bounded invocation;
- run SmartHomeSystem host tests and build the Soong app and imported libraries in the target AOSP tree;
- verify the app directory has no build-time network or path dependency outside the AOSP tree;
- inspect packaged ABIs and native libraries for the Raspberry Pi 4 arm64 target.

### Physical verification

- inspect 3.3 V wiring and pull-ups; scan simultaneous `0x5A` and `0x3C/0x3D` devices;
- press and release every physical keypad pad and verify the intended mapping without logging digits;
- provision and exchange vendor PDUs with Wi-Fi disabled;
- with the display off, verify a keypad event opens preview within a target of two seconds;
- confirm OV5647 in `dumpsys media.camera`, preview frames, and correct camera close/reopen behavior;
- benchmark YuNet, SFace, and both PAD candidates for FPS, latency distribution, CPU, RSS, and temperature on Raspberry Pi 4;
- run a documented local real/print/phone-replay PAD matrix; keep face unlock disabled if the gate fails;
- capture TM1026M enrollment, reboot persistence, match/non-match, deletion, and rollback serial evidence;
- observe GPIO4 and the physical relay for safe OFF and authorized ON/OFF behavior;
- unplug camera, keypad, BLE, and network independently and verify isolation.

Before flashing, resolve `/dev/ttyACM0` to the expected USB/by-id device, stop stale monitors, verify the image and factory-app offset, then flash `node_rfid_finger_print`. A successful flash is reported separately from physical behavior.

## 16. Delivery phases

### Phase 1: ESP32 keypad and local access

Create shared I2C ownership, MPR121 driver/task, keypad parser, master/user PIN store, recovery, command policy, grouped fingerprint workflow, vendor codecs, and firmware tests. Relay ownership remains unchanged.

### Phase 2: AOSP BLE Mesh and face application

Vendor the pinned Mesh dependencies for Soong, implement provisioner/proxy behavior, Camera2 controller, Home preview card, face enrollment/storage, YuNet/tracker/SFace/PAD adapters, active challenge, and host tests.

### Phase 3: Assertion and end-to-end evidence

Complete the P-256 challenge/assertion contract on both sides, run cross-language vectors, integrate relay authorization, benchmark on Raspberry Pi 4, validate attacks/failures, flash the verified ESP32 image, and collect physical evidence.

Each phase must keep unavailable capabilities visibly disabled and may not substitute stubs or static contract checks for runtime proof.

## 17. Acceptance criteria

The implementation is ready for user testing only when:

- the portable SmartHomeSystem folder builds under AOSP Android 15 with Soong;
- ESP firmware and all host/JVM tests pass without silent skips;
- keypad PIN unlock and every admin command enforce the approved master-PIN policy;
- Wi-Fi can be disabled while BLE Mesh keypad wake and local credentials still work;
- leaving Home or turning off the screen closes the camera, and a keypad event reopens it;
- no production Face Assertion can be created with an unverified model, incomplete PAD samples, failed head-turn challenge, or missing temporal consensus;
- ESP32 independently verifies assertions and remains the relay owner;
- physical serial, camera, Mesh, and relay results are reported with their evidence and limitations.

## 18. References

- Raspberry Pi camera documentation: https://www.raspberrypi.com/documentation/accessories/camera.html
- NXP MPR121 data sheet: https://www.nxp.com/docs/en/data-sheet/MPR121.pdf
- Espressif BLE Mesh terminology: https://docs.espressif.com/projects/esp-idf/en/v5.1.2/esp32c6/api-guides/esp-ble-mesh/ble-mesh-terminology.html
- Nordic Android nRF Mesh Library 3.4.0: https://github.com/NordicSemiconductor/Android-nRF-Mesh-Library
- Open Model Zoo anti-spoof-mn3: https://docs.openvino.ai/2023.3/omz_models_model_anti_spoof_mn3.html
