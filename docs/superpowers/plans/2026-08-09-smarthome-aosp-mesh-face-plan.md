# SmartHomeSystem AOSP Mesh and Face Pipeline Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Replace the BLE Mesh stubs, add lifecycle-safe CSI Camera2 preview, and implement the approved lightweight YuNet/SFace/PAD/head-turn/temporal face pipeline as an AOSP-buildable privileged app for Raspberry Pi 4.

**Architecture:** Pure Java codecs, policies, quality gates, and consensus logic remain host-testable. Kotlin Android adapters own Camera2, ONNX Runtime, Android Keystore, Nordic Mesh, and Compose lifecycle. Camera inference is event-driven; detection runs at 160x120 and 10–15 FPS, while recognition and PAD run only after their upstream gates pass.

**Tech Stack:** Android 15 platform APIs, Soong, Kotlin/Java, Jetpack Compose, Camera2, ONNX Runtime Android, Nordic Android nRF Mesh Library 3.4.0 vendored with pinned dependencies, Android Keystore, JUnit host tests.

## Global Constraints

- The folder must build after copying it under `packages/apps/SmartHomeSystem`; AOSP builds perform no Gradle or network fetch.
- Raspberry Pi Camera Rev 1.3 is consumed through the BSP Camera2/libcamera HAL as the `ov5647` camera, never through a hard-coded `/dev/video*` path.
- Camera opens only while Home is visible or during a bounded Mesh wake session; it closes when the app leaves Home, the display turns off, or the wake session expires.
- Preview is a small 4:3 card on the main screen. Inference gets a separate low-resolution YUV stream so preview rendering does not copy Bitmaps per frame.
- Face unlock stays disabled if any model is absent, fails its integrity record, fails a golden-vector test, or has not passed Raspberry Pi PAD calibration.
- Neither face crops, embeddings, Mesh keys, PIN digits, nor challenge secrets are logged or sent through HTTP.
- BLE Mesh is the primary offline path. HTTP/Firebase failures must not block wake, challenge, assertion, or local credential operation.

---

### Task 1: Vendor the Nordic Mesh runtime and pin the AOSP dependency surface

**Files:**
- Create: `SmartHomeSystem/libs/mesh/mesh-3.4.0.aar`
- Create: `SmartHomeSystem/libs/mesh/gson-2.11.0.jar`
- Create: `SmartHomeSystem/libs/mesh/core-1.58.0.0.jar`
- Create: `SmartHomeSystem/libs/mesh/prov-1.58.0.0.jar`
- Create: `SmartHomeSystem/libs/mesh/DEPENDENCIES.md`
- Create: `SmartHomeSystem/libs/mesh/LICENSES/`
- Modify: `SmartHomeSystem/Android.bp`

**Interfaces:** Produces pinned Soong imports for the Mesh AAR and its runtime jars; consumes platform annotation/Room modules only when verified class references require them.

- [ ] **Step 1: Record exact Maven coordinates, source URLs, SHA-256 values, licenses, and imported classes in `DEPENDENCIES.md`.**
- [ ] **Step 2: Add Soong imports and run `m SmartHomeSystem -j2`; verify Soong names missing local artifacts and never attempts remote resolution.**
- [ ] **Step 3: Acquire official Maven Central artifacts once, verify hashes, vendor license texts, and add only dependencies proven by bytecode inspection.**
- [ ] **Step 4: Sync the portable tree to AOSP and run `m SmartHomeSystem -j2` until dependency/manifest merge passes.**
- [ ] **Step 5: Commit:**

```bash
git add SmartHomeSystem/Android.bp SmartHomeSystem/libs/mesh
git commit -m "build(smarthome): vendor offline BLE Mesh runtime"
```

### Task 2: Replace vendor protocol stubs with fixed binary codecs

**Files:**
- Create: `SmartHomeSystem/src/com/android/smarthome/mesh/MeshVendorCodec.java`
- Create: `SmartHomeSystem/src/com/android/smarthome/mesh/MeshMessages.java`
- Create: `SmartHomeSystem/tests/com/android/smarthome/mesh/MeshVendorCodecTest.java`
- Delete: `SmartHomeSystem/src/com/android/smarthome/mesh/VendorModelProtocolStub.java`
- Modify: `SmartHomeSystem/Android.bp`

**Interfaces:** Produces exact version-1 encoders/decoders for opcode bytes `0x03` through `0x09` under company ID `0x02E5`; consumes the same big-endian layouts and maximum sizes as firmware `access_mesh_protocol.h`.

- [ ] **Step 1: Add failing golden-vector and malformed-payload tests.**

```java
byte[] encoded = MeshVendorCodec.encodeKeypadActivity(0x11223344, 0x55667788, 1);
assertArrayEquals(new byte[] {1,0x11,0x22,0x33,0x44,0x55,0x66,0x77,(byte)0x88,1}, encoded);
assertThrows(ProtocolException.class,
        () -> MeshVendorCodec.decodeKeypadActivity(new byte[] {1,0,0}));
```

Cover every opcode, exact length, reserved flags, truncated/extra data, unknown version, nonce size, and assertion maximum.

- [ ] **Step 2: Run RED with `m SmartHomeSystemUnitTests -j2`; expected failure is missing codec symbols.**
- [ ] **Step 3: Implement bounded immutable messages with defensive array copies, exact-length checks, and `ByteOrder.BIG_ENDIAN`; no type may contain keypad digits.**
- [ ] **Step 4: Run `m SmartHomeSystemUnitTests -j2` and `atest SmartHomeSystemUnitTests` GREEN.**
- [ ] **Step 5: Commit:**

```bash
git add SmartHomeSystem/Android.bp SmartHomeSystem/src/com/android/smarthome/mesh SmartHomeSystem/tests/com/android/smarthome/mesh
git commit -m "feat(smarthome): define access Mesh vendor protocol"
```

### Task 3: Implement Nordic provisioner, proxy transport, and persistent Mesh state

**Files:**
- Create: `SmartHomeSystem/src/com/android/smarthome/mesh/MeshSessionStateMachine.java`
- Create: `SmartHomeSystem/tests/com/android/smarthome/mesh/MeshSessionStateMachineTest.java`
- Create: `SmartHomeSystem/src/com/android/smarthome/mesh/MeshNetworkRepository.kt`
- Create: `SmartHomeSystem/src/com/android/smarthome/mesh/NordicMeshController.kt`
- Modify: `SmartHomeSystem/src/com/android/smarthome/mesh/BleMeshService.kt`
- Delete: `SmartHomeSystem/src/com/android/smarthome/mesh/BleMeshProvisionerStub.java`
- Modify: `SmartHomeSystem/AndroidManifest.xml`

**Interfaces:** Produces provision, reconnect, AppKey bind, publication/proxy-filter configure, send, and callbacks for keypad activity/assertion result/enrollment request; consumes `MeshManagerApi` PDUs and platform `BluetoothGatt` transport.

- [ ] **Step 1: Add failing state tests for PB-GATT provisioning, proxy reconnect, service discovery/MTU/notification failure, bounded backoff, duplicate event suppression by boot ID/sequence, and stop cancellation.**
- [ ] **Step 2: Implement the pure transition model; Android callbacks post typed events onto one serialized executor and never block.**
- [ ] **Step 3: Encrypt Nordic network JSON using AES-GCM with a non-exportable Android Keystore key, atomic replacement, and authenticate-before-parse. Corruption denies Mesh operation.**
- [ ] **Step 4: Integrate Nordic 3.4.0, provision and configure company/model/AppKey/publication/proxy filter, then run:**

```bash
m SmartHomeSystemUnitTests SmartHomeSystem -j2
atest SmartHomeSystemUnitTests
```

- [ ] **Step 5: Commit:**

```bash
git add SmartHomeSystem/src/com/android/smarthome/mesh SmartHomeSystem/tests/com/android/smarthome/mesh SmartHomeSystem/AndroidManifest.xml
git commit -m "feat(smarthome): implement offline BLE Mesh provisioner"
```

### Task 4: Add lifecycle-safe Camera2 preview and low-resolution analysis stream

**Files:**
- Create: `SmartHomeSystem/src/com/android/smarthome/camera/CameraLifecyclePolicy.java`
- Create: `SmartHomeSystem/tests/com/android/smarthome/camera/CameraLifecyclePolicyTest.java`
- Create: `SmartHomeSystem/src/com/android/smarthome/camera/YuvFrame.kt`
- Create: `SmartHomeSystem/src/com/android/smarthome/camera/CameraAccessController.kt`
- Create: `SmartHomeSystem/src/com/android/smarthome/gateway/ui/CameraPreviewCard.kt`
- Modify: `SmartHomeSystem/src/com/android/smarthome/gateway/ui/DashboardActivity.kt`
- Modify: `SmartHomeSystem/src/com/android/smarthome/gateway/ui/SmartHomeApp.kt`
- Modify: `SmartHomeSystem/AndroidManifest.xml`

**Interfaces:** Policy consumes `homeVisible`, `displayInteractive`, `meshWakeDeadline`, `surfaceReady`, and permission; controller produces a preview surface plus YUV_420_888 frames capped at 160x120 and 15 FPS.

- [ ] **Step 1: Add failing truth-table tests: Home+screen opens; leaving Home/screen-off closes; keypad wake is bounded; missing surface/permission denies; callbacks are idempotent.**
- [ ] **Step 2: Implement the pure `CLOSED/OPENING/STREAMING/CLOSING` policy and run host tests GREEN.**
- [ ] **Step 3: Implement Camera2 using BSP-discovered characteristics, one preview and one YUV surface, `acquireLatestImage`, immediate image close, and one-pending-frame executor.**
- [ ] **Step 4: Integrate the 4:3 Compose preview without Bitmap frame state; forward lifecycle/display/navigation signals and tear down device/session/thread on close.**
- [ ] **Step 5: Run `m SmartHomeSystemUnitTests SmartHomeSystem -j2`, `atest SmartHomeSystemUnitTests`, then commit:**

```bash
git add SmartHomeSystem/src/com/android/smarthome/camera SmartHomeSystem/src/com/android/smarthome/gateway/ui SmartHomeSystem/AndroidManifest.xml SmartHomeSystem/tests/com/android/smarthome/camera
git commit -m "feat(smarthome): add lifecycle-safe CSI camera preview"
```

### Task 5: Implement CPU tracker, quality gate, randomized head turn, and temporal consensus

**Files:**
- Create: `SmartHomeSystem/src/com/android/smarthome/face/FaceObservation.java`
- Create: `SmartHomeSystem/src/com/android/smarthome/face/FaceTracker.java`
- Create: `SmartHomeSystem/src/com/android/smarthome/face/FaceQualityGate.java`
- Create: `SmartHomeSystem/src/com/android/smarthome/face/HeadTurnChallenge.java`
- Create: `SmartHomeSystem/src/com/android/smarthome/face/TemporalConsensus.java`
- Create: `SmartHomeSystem/tests/com/android/smarthome/face/FacePipelinePolicyTest.java`

**Interfaces:** Consumes boxes and five landmarks; produces stable track IDs, quality decisions, left/right challenge progress, and one `GRANT`, `DENY`, or `EXPIRED` terminal result.

- [ ] **Step 1: Add failing sequence tests for IoU tracking, minimum size, blur/exposure/pose, multi-face denial, identity hysteresis, 3–5 PAD samples across 0.6–1.2 s, static landmarks, track swap, timeout, and reset.**
- [ ] **Step 2: Implement allocation-bounded pure logic with monotonic time, fixed observation ring, one candidate, normalized landmarks, and injected challenge randomness.**
- [ ] **Step 3: Run `m SmartHomeSystemUnitTests -j2` and `atest SmartHomeSystemUnitTests` GREEN.**
- [ ] **Step 4: Commit:**

```bash
git add SmartHomeSystem/src/com/android/smarthome/face SmartHomeSystem/tests/com/android/smarthome/face
git commit -m "feat(smarthome): add gated face consensus policy"
```

### Task 6: Add YuNet, SFace, and swappable PAD ONNX adapters

**Files:**
- Create: `SmartHomeSystem/src/com/android/smarthome/face/OrtModelSession.kt`
- Create: `SmartHomeSystem/src/com/android/smarthome/face/YuNetDetector.kt`
- Create: `SmartHomeSystem/src/com/android/smarthome/face/SFaceRecognizer.kt`
- Create: `SmartHomeSystem/src/com/android/smarthome/face/PadEngine.kt`
- Create: `SmartHomeSystem/src/com/android/smarthome/face/FacePipelineController.kt`
- Create: `SmartHomeSystem/tools/verify_face_models.py`
- Create: `SmartHomeSystem/models/face/MODEL_MANIFEST.json`
- Create: `SmartHomeSystem/models/face/yunet.onnx`
- Create: `SmartHomeSystem/models/face/sface.onnx`
- Create: `SmartHomeSystem/models/face/minifasnetv2.onnx`
- Create: `SmartHomeSystem/models/face/anti-spoof-mn3.onnx`
- Create: `SmartHomeSystem/tests/com/android/smarthome/face/ModelContractTest.java`

**Interfaces:** YuNet returns boxes/scores/five landmarks; SFace returns normalized embeddings; PAD returns calibrated live score and model ID.

- [ ] **Step 1: Create a manifest with exact official URL, license, SHA-256, tensor names/shapes/dtypes, color order, normalization, and output semantics; add failing absent/hash/shape/golden-tensor tests.**
- [ ] **Step 2: Run RED with `python3 SmartHomeSystem/tools/verify_face_models.py` and `m SmartHomeSystemUnitTests -j2`.**
- [ ] **Step 3: Reproducibly acquire/export official OpenCV YuNet/SFace, upstream MiniFASNetV2, and official Open Model Zoo `anti-spoof-mn3`; implement close-safe ORT adapters with reused buffers and conservative threads.**
- [ ] **Step 4: Wire the exact schedule: YuNet 10–15 FPS → CPU tracker/quality → SFace on good crop → PAD after candidate → randomized head turn after 3–5 passing PAD samples → consensus. It emits no unlock directly.**
- [ ] **Step 5: Verify and commit:**

```bash
python3 SmartHomeSystem/tools/verify_face_models.py
m SmartHomeSystemUnitTests SmartHomeSystem -j2
atest SmartHomeSystemUnitTests
git add SmartHomeSystem/src/com/android/smarthome/face SmartHomeSystem/tests/com/android/smarthome/face SmartHomeSystem/models/face SmartHomeSystem/tools/verify_face_models.py
git commit -m "feat(smarthome): add lightweight gated face inference"
```

### Task 7: Encrypt face credentials and implement controlled enrollment

**Files:**
- Create: `SmartHomeSystem/src/com/android/smarthome/face/FaceCredentialRepository.kt`
- Create: `SmartHomeSystem/src/com/android/smarthome/face/FaceEnrollmentController.kt`
- Create: `SmartHomeSystem/tests/com/android/smarthome/face/FaceEnrollmentPolicyTest.java`
- Modify: `SmartHomeSystem/src/com/android/smarthome/mesh/BleMeshService.kt`

- [ ] **Step 1: Add failing tests for admin request expiry, multi-face denial, sample diversity, atomic replace, corrupt ciphertext, model mismatch, cancellation, and rollback.**
- [ ] **Step 2: Store only embeddings plus model/calibration metadata using unique-nonce AES-GCM, authenticated headers, atomic replace, and a non-exportable Keystore key; discard transient crops.**
- [ ] **Step 3: Integrate bounded pose prompts and generic opcode `0x09` result; enrollment never energizes the relay.**
- [ ] **Step 4: Run AOSP tests/build and commit:**

```bash
m SmartHomeSystemUnitTests SmartHomeSystem -j2
atest SmartHomeSystemUnitTests
git add SmartHomeSystem/src/com/android/smarthome/face SmartHomeSystem/tests/com/android/smarthome/face SmartHomeSystem/src/com/android/smarthome/mesh/BleMeshService.kt
git commit -m "feat(smarthome): add encrypted face enrollment"
```

### Task 8: Integrate camera, Mesh wake, and visible state in the gateway service

**Files:**
- Modify: `SmartHomeSystem/src/com/android/smarthome/gateway/SmartHomeGatewayService.kt`
- Modify: `SmartHomeSystem/src/com/android/smarthome/gateway/ui/DashboardActivity.kt`
- Modify: `SmartHomeSystem/src/com/android/smarthome/gateway/ui/SmartHomeController.kt`
- Modify: `SmartHomeSystem/src/com/android/smarthome/gateway/ui/SmartHomeApp.kt`
- Modify: `SmartHomeSystem/src/com/android/smarthome/gateway/ui/CameraPreviewCard.kt`
- Modify: `SmartHomeSystem/AndroidManifest.xml`

- [ ] **Step 1: Add service-boundary tests showing one nonduplicate keypad event extends a bounded wake, leaving Home/screen-off closes, and HTTP/Firebase errors cannot affect Mesh/camera.**
- [ ] **Step 2: Keep existing remote RTSP/object detection isolated; local access preview uses Camera2 only. Declare Android 15 camera permission and foreground-service type.**
- [ ] **Step 3: Surface stable states: Camera off, Waking, Finding face, Checking identity, Checking liveness, Turn left/right, Verified, generic denial.**
- [ ] **Step 4: Run full app tests/build and commit:**

```bash
m SmartHomeSystemUnitTests SmartHomeSystem -j2
atest SmartHomeSystemUnitTests
git add SmartHomeSystem/src/com/android/smarthome/gateway SmartHomeSystem/AndroidManifest.xml
git commit -m "feat(smarthome): integrate camera wake and face UI"
```

### Task 9: Raspberry Pi performance and PAD calibration gate

**Files:**
- Create: `SmartHomeSystem/tools/benchmark_face_pipeline.sh`
- Create: `SmartHomeSystem/docs/FACE_PIPELINE_VALIDATION.md`
- Modify: `SmartHomeSystem/models/face/MODEL_MANIFEST.json`
- Modify: `SmartHomeSystem/CONFIG_REQUIRED.md`

- [ ] **Step 1: Add non-authorizing benchmark mode reporting per-stage p50/p95, CPU, RSS, thermal state, and dropped frames.**
- [ ] **Step 2: Build/install exact artifact with `m SmartHomeSystem -j2` and `adb install -r out/target/product/rpi4/system/priv-app/SmartHomeSystem/SmartHomeSystem.apk`.**
- [ ] **Step 3: Compare both PAD candidates on separate calibration/evaluation trials for real faces, prints, and phone replays under identical crops; report APCER/BPCER.**
- [ ] **Step 4: Write selected model hash/thresholds/sample count/thermal profile into the manifest only if acceptance bounds pass; otherwise keep `faceUnlockEnabled=false`.**
- [ ] **Step 5: Commit evidence without biometric samples:**

```bash
git add SmartHomeSystem/tools/benchmark_face_pipeline.sh SmartHomeSystem/docs/FACE_PIPELINE_VALIDATION.md SmartHomeSystem/models/face/MODEL_MANIFEST.json SmartHomeSystem/CONFIG_REQUIRED.md
git commit -m "docs(smarthome): gate face unlock on Pi PAD evidence"
```
