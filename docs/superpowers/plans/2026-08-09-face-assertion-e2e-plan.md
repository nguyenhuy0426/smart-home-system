# Face Assertion and End-to-End Access Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Join the verified Android face decision to the ESP32 relay owner through a replay-resistant, signed BLE Mesh Face Assertion, then build, flash, and physically validate the complete offline path.

**Architecture:** Firmware issues a fresh nonce challenge. Android signs fixed big-endian claims with an Android Keystore P-256 key. Firmware verifies the write-once public key, nonce, boot/session identity, decision, and ten-second freshness before submitting a synthetic credential to the existing relay owner. Cross-language golden vectors prevent codec drift.

**Tech Stack:** Java/Kotlin JCA and Android Keystore, C11 and mbedTLS ECDSA, ESP encrypted NVS, ESP-BLE-MESH, Soong/atest, CMake/CTest, PlatformIO, esptool serial flashing.

## Global Constraints

- The private key never leaves Android Keystore. Firmware stores only the approved public key in write-once encrypted NVS.
- Curve is NIST P-256. Signature wire format is exactly 64-byte raw `r || s`; signing normalizes to canonical low-S and verification rejects high-S.
- Claims and challenges are versioned, fixed-length, big-endian, and covered byte-for-byte by the signature.
- A 16-byte CSPRNG nonce is single-use, tied to the current firmware boot ID and sequence, and expires after ten seconds.
- Duplicate, stale, malformed, unknown-key, wrong-node, wrong-model, and failed-PAD assertions fail closed and never reach the relay queue.
- Only the existing relay owner writes GPIO4.
- Code/build/test success is distinct from Mesh radio, camera, keypad, fingerprint, and relay proof.

---

### Task 1: Freeze cross-language challenge and assertion layouts

**Files:**
- Create: `node_rfid_finger_print/include/face_assertion.h`
- Create: `node_rfid_finger_print/src/face_assertion.c`
- Modify: `node_rfid_finger_print/test/test_access_security.c`
- Create: `SmartHomeSystem/src/com/android/smarthome/security/FaceAssertionCodec.java`
- Create: `SmartHomeSystem/tests/com/android/smarthome/security/FaceAssertionCodecTest.java`
- Create: `docs/protocol/FACE_ASSERTION_V1.md`
- Create: `docs/protocol/face_assertion_v1_vectors.json`

**Interfaces:** Produces fixed codecs containing version, key ID, node address, boot ID, sequence, issued/expiry monotonic seconds, decision flags, policy version, model-set hash, and 16-byte nonce; signature is a separate 64-byte field.

- [ ] **Step 1: Write one canonical JSON vector and failing C/Java tests for exact hex, round trip, unsigned boundaries, trailing data, zero nonce, invalid decisions, expiry-before-issue, and reserved flags.**
- [ ] **Step 2: Run RED:**

```bash
cmake --build /tmp/access-node-tests --target access_security_tests
cd /home/huynn/aosp/source
m SmartHomeSystemUnitTests -j2
```

- [ ] **Step 3: Implement explicit big-endian C helpers and Java `ByteBuffer`; require exact lengths and never cast packed platform structs.**
- [ ] **Step 4: Run both suites GREEN and commit:**

```bash
ctest --test-dir /tmp/access-node-tests --output-on-failure
m SmartHomeSystemUnitTests -j2
atest SmartHomeSystemUnitTests
git add node_rfid_finger_print/include/face_assertion.h node_rfid_finger_print/src/face_assertion.c node_rfid_finger_print/test/test_access_security.c SmartHomeSystem/src/com/android/smarthome/security/FaceAssertionCodec.java SmartHomeSystem/tests/com/android/smarthome/security/FaceAssertionCodecTest.java docs/protocol
git commit -m "feat(access): freeze face assertion wire format"
```

### Task 2: Implement Android Keystore P-256 signer and enrollment export

**Files:**
- Create: `SmartHomeSystem/src/com/android/smarthome/security/FaceAssertionSigner.kt`
- Create: `SmartHomeSystem/src/com/android/smarthome/security/EcdsaSignatureFormat.java`
- Create: `SmartHomeSystem/tests/com/android/smarthome/security/EcdsaSignatureFormatTest.java`
- Modify: `SmartHomeSystem/src/com/android/smarthome/face/FacePipelineController.kt`

**Interfaces:** Produces non-exportable alias `smarthome_face_assertion_p256_v1`, stable key ID, X9.62 uncompressed public point, and raw low-S signatures; consumes terminal face consensus plus a live challenge.

- [ ] **Step 1: Add failing DER/raw tests covering high-bit padding, invalid/negative/zero r/s, wrong size, high-S normalization, and known P-256 verification vector.**
- [ ] **Step 2: Implement strict signature conversion and generate the P-256 key for SHA-256 signing; private key export is impossible.**
- [ ] **Step 3: Refuse signing unless identity, PAD, head turn, challenge, and consensus belong to the same active track/session.**
- [ ] **Step 4: Build/test and commit:**

```bash
m SmartHomeSystemUnitTests SmartHomeSystem -j2
atest SmartHomeSystemUnitTests
git add SmartHomeSystem/src/com/android/smarthome/security SmartHomeSystem/tests/com/android/smarthome/security SmartHomeSystem/src/com/android/smarthome/face/FacePipelineController.kt
git commit -m "feat(smarthome): sign face assertions in Keystore"
```

### Task 3: Provision and lock the Android public key on ESP32-S3

**Files:**
- Create: `node_rfid_finger_print/include/face_key_store.h`
- Create: `node_rfid_finger_print/src/face_key_store.c`
- Modify: `node_rfid_finger_print/include/access_mesh_protocol.h`
- Modify: `node_rfid_finger_print/src/access_mesh_protocol.c`
- Modify: `node_rfid_finger_print/src/main.c`
- Extend: `node_rfid_finger_print/test/test_access_security.c`

**Interfaces:** Produces `face_key_store_provision_once`, `face_key_store_load`, and `face_key_store_is_locked`; consumes a physically authorized master-admin session so Mesh alone cannot replace the key.

- [ ] **Step 1: Add failing tests: first provision succeeds, identical replay is idempotent, replacement fails, simulated power loss retains old state, malformed/off-curve keys fail, corrupt NVS disables face assertions.**
- [ ] **Step 2: Validate the uncompressed point with mbedTLS, atomically store version/key ID/public point in encrypted-capable NVS, reload/revalidate, then lock. PIN recovery preserves this namespace.**
- [ ] **Step 3: Run host/build verification and commit:**

```bash
ctest --test-dir /tmp/access-node-tests --output-on-failure
pio run --project-dir node_rfid_finger_print -e esp32-s3-devkitc-1
git add node_rfid_finger_print/include/face_key_store.h node_rfid_finger_print/src/face_key_store.c node_rfid_finger_print/include/access_mesh_protocol.h node_rfid_finger_print/src/access_mesh_protocol.c node_rfid_finger_print/src/main.c node_rfid_finger_print/test/test_access_security.c
git commit -m "feat(access): pin face assertion public key"
```

### Task 4: Add nonce lifecycle, replay cache, and firmware verification

**Files:**
- Create: `node_rfid_finger_print/include/face_assertion_verifier.h`
- Create: `node_rfid_finger_print/src/face_assertion_verifier.c`
- Modify: `node_rfid_finger_print/src/ble_mesh_handler.c`
- Modify: `node_rfid_finger_print/src/main.c`
- Extend: `node_rfid_finger_print/test/test_access_security.c`

**Interfaces:** Produces challenges from `esp_fill_random`, bounded pending slots, safe terminal reasons, and verified face credentials; consumes decoded opcode `0x07` plus locked public key.

- [ ] **Step 1: Add failing tests for valid signature, bit flip, high-S, wrong key/node/boot/sequence/nonce/model, expired/future timestamps, nonce reuse, reboot replay, full table, and time wrap.**
- [ ] **Step 2: Mesh callback copies only a bounded payload to a queue. Verify structure, outstanding challenge, freshness, model/policy allowlist, signature, and single-use state outside callback context.**
- [ ] **Step 3: Consume the nonce on every syntactically valid attempt. Submit success as a credential-source enum through the existing access/relay queue; denial publishes generic opcode `0x08`.**
- [ ] **Step 4: Run verification and commit:**

```bash
ctest --test-dir /tmp/access-node-tests --output-on-failure
pio run --project-dir node_rfid_finger_print -e esp32-s3-devkitc-1
git add node_rfid_finger_print/include/face_assertion_verifier.h node_rfid_finger_print/src/face_assertion_verifier.c node_rfid_finger_print/src/ble_mesh_handler.c node_rfid_finger_print/src/main.c node_rfid_finger_print/test/test_access_security.c
git commit -m "feat(access): verify replay-safe face assertions"
```

### Task 5: Join Android challenge handling to the face pipeline

**Files:**
- Create: `SmartHomeSystem/src/com/android/smarthome/face/FaceAssertionCoordinator.kt`
- Create: `SmartHomeSystem/src/com/android/smarthome/face/FaceAssertionStateMachine.java`
- Create: `SmartHomeSystem/tests/com/android/smarthome/face/FaceAssertionStateMachineTest.java`
- Modify: `SmartHomeSystem/src/com/android/smarthome/mesh/NordicMeshController.kt`
- Modify: `SmartHomeSystem/src/com/android/smarthome/face/FacePipelineController.kt`
- Modify: `SmartHomeSystem/src/com/android/smarthome/gateway/SmartHomeGatewayService.kt`

- [ ] **Step 1: Add failing race tests: challenge-before-grant, grant-before-challenge wait, expiry, identity/track change, camera close, restart, duplicate result, disconnect/reconnect, exactly-once send.**
- [ ] **Step 2: Implement one serialized coordinator binding challenge and face evidence to the same session. Cancellation zeroizes nonce copies; reconnect never resends after deadline.**
- [ ] **Step 3: Build/test and commit:**

```bash
m SmartHomeSystemUnitTests SmartHomeSystem -j2
atest SmartHomeSystemUnitTests
git add SmartHomeSystem/src/com/android/smarthome/face SmartHomeSystem/tests/com/android/smarthome/face SmartHomeSystem/src/com/android/smarthome/mesh/NordicMeshController.kt SmartHomeSystem/src/com/android/smarthome/gateway/SmartHomeGatewayService.kt
git commit -m "feat(smarthome): coordinate face assertion over Mesh"
```

### Task 6: Run cross-language, full-build, and portable-tree verification

**Files:**
- Create: `tools/verify_face_assertion_vectors.py`
- Create: `SmartHomeSystem/tools/verify_portable_tree.sh`
- Modify: `node_rfid_finger_print/test/README.md`
- Modify: `SmartHomeSystem/ARCHITECTURE.md`

- [ ] **Step 1: Clean and run all firmware host tests plus shared vectors:**

```bash
rm -rf /tmp/access-node-tests
cmake -S node_rfid_finger_print/test -B /tmp/access-node-tests
cmake --build /tmp/access-node-tests
ctest --test-dir /tmp/access-node-tests --output-on-failure
python3 tools/verify_face_assertion_vectors.py
```

- [ ] **Step 2: Build firmware and app production artifacts:**

```bash
pio run --project-dir node_rfid_finger_print -e esp32-s3-devkitc-1
cd /home/huynn/aosp/source
m SmartHomeSystemUnitTests SmartHomeSystem -j2
atest SmartHomeSystemUnitTests
```

- [ ] **Step 3: Make `verify_portable_tree.sh` check artifacts, hashes, licenses, Soong names, forbidden absolute source paths, remaining stubs, and remote build actions.**
- [ ] **Step 4: Commit:**

```bash
git add tools/verify_face_assertion_vectors.py SmartHomeSystem/tools/verify_portable_tree.sh node_rfid_finger_print/test/README.md SmartHomeSystem/ARCHITECTURE.md
git commit -m "test(access): verify face assertion end to end"
```

### Task 7: Resolve `/dev/ttyACM0`, flash safely, and collect physical evidence

**Files:**
- Create: `docs/validation/ACCESS_HARDWARE_VALIDATION.md`
- Modify: `node_rfid_finger_print/docs/TM1026M_SERIAL_EVIDENCE.md` only with observed serial bytes
- Modify: `SmartHomeSystem/docs/FACE_PIPELINE_VALIDATION.md` only with measured results

- [ ] **Step 1: Compare `/dev/ttyACM0` against `/dev/serial/by-id/*`, USB VID/PID/serial, and PlatformIO board detection; stop stale serial monitors. If identity is ambiguous, do not flash.**
- [ ] **Step 2: Flash with the verified project configuration:**

```bash
pio run --project-dir node_rfid_finger_print -e esp32-s3-devkitc-1 --target upload --upload-port /dev/ttyACM0
```

Do not hard-code a raw factory offset outside the verified PlatformIO partition/upload configuration.

- [ ] **Step 3: Require boot evidence for safe-OFF relay, one I2C owner, OLED+MPR121, twelve keys, master bootstrap/recovery, PIN lockout persistence, and grouped fingerprint serial ACK/match.**
- [ ] **Step 4: With Wi-Fi off, press a key while inactive and observe bounded camera wake, preview, YuNet cadence, identity, PAD, head turn, nonce, accepted signature, and relay pulse. Print/phone replay must deny with no pulse.**
- [ ] **Step 5: Replay/delay/corrupt assertions, reboot either endpoint, disconnect proxy, leave Home, and turn display off; each must deny/cancel while relay ownership remains intact.**
- [ ] **Step 6: Record redacted serial logs, observable relay behavior, APK/firmware/model hashes, build fingerprint, thermal state, and exact pass/fail; never mark an unobserved step passed.**
