# UniFace Recognition Backend + AOSP Relocation Design

Date: 2026-08-16
Status: approved in conversation (Part A + Part B); awaiting written-spec review
Targets: `secure-face-access-3ddfa`, `SmartHomeSystem` (moving to `/home/huynn/aosp/source/packages/apps`), KonstaKANG AOSP 15 for Raspberry Pi 4 (`aosp_rpi4-bp1a-userdebug`)

This document extends [2026-08-09-aosp-face-keypad-ble-mesh-access-design.md](2026-08-09-aosp-face-keypad-ble-mesh-access-design.md). That document's invariants, BLE Mesh protocol, keypad/PIN/RFID/fingerprint design, and Face Assertion wire format are unchanged and are not repeated here except where this work touches them directly.

## 1. Purpose

`secure-face-access-3ddfa` migrated its recognition backend from 3DDFA_V2+SFace to UniFace (RetinaFace-mnet025 detector, ArcFace-mnet 512-d recognizer, MiniFASNet V1SE+V2 passive PAD ensemble) on 2026-08-16. The Android face pipeline in `SmartHomeSystem` still runs the old stack (YuNet detector, SFace 128-d recognizer, OMZ anti-spoof-mn3 PAD) and has never had a working enrollment path — `FaceCredentialRepository.replace()` has zero callers in the codebase, so face unlock cannot function today regardless of model choice.

This design does two things:

1. Brings the Android recognizer and PAD model up to the same accuracy tier as the verified Python reference, without discarding the parts of the existing Android pipeline that already work.
2. Relocates `SmartHomeSystem` into `/home/huynn/aosp/source/packages/apps` and gets it building under Soong against the KonstaKANG AOSP 15 tree for Raspberry Pi 4, on a 14 GiB laptop, without the build crashing.

## 2. Scope and non-goals

### In scope

- Swapping the Android recognizer (SFace → ArcFace, 512-d) and PAD engine (anti-spoof-mn3 → MiniFASNet V1SE+V2 ensemble), keeping YuNet as the detector.
- Adding the second-best-margin anti-collision check to `FaceCredentialRepository.match()`.
- Bumping the credential storage format (128-d → 512-d, new `modelHash`, format version increment) and moving the AES-256-GCM/Keystore design forward, unchanged in mechanism.
- Building the first working enrollment path (`FaceEnrollmentController`), gated behind the existing authenticated ESP32 master-PIN (`*002#`) command over BLE Mesh, on-device on the RPi4 — no cross-system template export.
- Moving `SmartHomeSystem` to `packages/apps` and getting `m SmartHomeSystem` green under Soong.
- RAM/crash-safe build configuration for this specific 14 GiB laptop.

### Non-goals

- Porting RetinaFace or the standalone HeadPose model to Android. YuNet remains the detector; pose continues to be derived from YuNet's landmarks as today.
- Cross-system template export/import between the Python reference and Android (enrollment happens independently on each side).
- Setting `face_unlock_enabled: true` or `threshold_calibrated: true`. Both stay gated until on-device calibration against real OV5647 captures is done (Phase 4 below).
- Any change to the BLE Mesh transport, Face Assertion signing/verification protocol, or ESP32 relay ownership — these are governed entirely by the 2026-08-09 spec and are out of scope here.
- Restoring Google Sign-In on the AOSP copy — this tree has no GMS/Play Services prebuilt, so it cannot function regardless of this work.

## 3. Existing grounding

- `/home/huynn/aosp/source/packages/apps/SmartHomeSystem` is the authoritative, further-along copy (camera/face/mesh/security code the `smart_home/` copy lacks); it is the one this design edits.
- The existing Android face pipeline (`FacePipelineController`, `FaceTracker`, `FaceQualityGate`, `TemporalConsensus`, `HeadTurnChallenge`) is sound orchestration scaffolding; only the recognizer and PAD stages are being replaced.
- `FaceCredentialRepository.kt` hardcodes 128-dimension embeddings in five places and has no second-best-margin check — both must change.
- `FacePipelineController.kt` hardcodes SFace-tuned cosine thresholds (`.60`, `.55`, `.80`) passed into `TemporalConsensus`; these are model-specific and must come from `MODEL_MANIFEST.json` instead, since ArcFace's threshold differs from SFace's.
- `secure-face-access-3ddfa/models/uniface_cache/` does not exist yet — the five UniFace ONNX weights (`retinaface_mnet025.onnx`, `arcface_mnet.onnx`, `minifasnet_v1se.onnx`, `minifasnet_v2.onnx`, `headpose_mobilenetv2.onnx`) are not downloaded. Their SHA-256 digests are pinned in `models/checksums.sha256`, sourced from `uniface.constants.MODEL_REGISTRY`.
- `secure-face-access-3ddfa/PROJECT_STATUS.md` confirms the migration compiles and passes 76 unit tests, but explicitly has NOT verified real ONNX inference, model downloads, or production accuracy, and mandates re-enrollment (512-d templates are incompatible with the old 128-d ones) plus local threshold calibration before `threshold_calibrated: true`.
- The AOSP tree at `/home/huynn/aosp/source` has a confirmed prior successful build: `out/target/product/rpi4/build_fingerprint.txt` shows `Raspberry/aosp_rpi4/rpi4:15/BP1A.250505.005/eng.huynn:userdebug/test-keys` — i.e. `bp1a` release config + `userdebug` variant already builds on this tree. `SmartHomeSystem` itself has never been confirmed to build under Soong.
- `device/brcm/rpi4/device.mk` wires the OV5647/5MP CSI camera entirely through the existing libcamera HAL (`com.android.hardware.camera.libcamera`, `soong_config_set(libcamera,ipa,vc4)`) and standard Camera2 — no custom camera HAL work is needed.
- `out/` already contains 87 GB of a completed build (`soong`=59G, `target`=21G, `host`=5.5G) — incremental builds reuse this.
- `systemd-oomd` is active and enabled with `ManagedOOMMemoryPressure=kill` and `ManagedOOMMemoryPressureLimit=50%` scoped to `user@.service` — this, not a single-process OOM, is the most likely cause of past build crashes on this machine.

## 4. Recognition pipeline architecture

```text
Camera2 (OV5647) --> YuvFrame --> YuNetDetector (unchanged)
                                        |
                                  FaceTracker / FaceQualityGate (unchanged)
                                        |
                         +--------------+--------------+
                         |                             |
                 ArcFaceRecognizer              MiniFASNet PAD ensemble
                 (512-d, replaces SFace)        (V1SE + V2, replaces anti-spoof-mn3)
                         |                             |
                 FaceCredentialRepository       TemporalConsensus / HeadTurnChallenge
                 (v2 storage, margin check)             (unchanged orchestration)
                         |
                 FaceEnrollmentController (new)
                 gated by ESP32 master-PIN (*002#) over BLE Mesh
```

The detector stays YuNet because it already runs on-device with proven latency and the Hybrid decision (made in Part A) explicitly avoids porting RetinaFace/HeadPose — pose is derived from YuNet's landmarks, matching current behavior.

### 4.1 Recognizer: `SFaceRecognizer.kt` → `ArcFaceRecognizer.kt`

Same `OrtModelSession` wrapper pattern, new model, new output width. Before writing this file:

1. Download and SHA-256-verify `models/uniface_cache/arcface_mnet.onnx` against `secure-face-access-3ddfa/models/checksums.sha256`.
2. Inspect its real ONNX input/output tensor names and shapes (do not assume `data`/`fc1` carry over from SFace — those are SFace-specific).
3. Confirm the 112x112 input convention and normalization (`(value-127.5)/128`) still hold for ArcFace-mnet; UniFace's own preprocessing in `uniface_vision.py` is the reference if it differs.

Output changes from a 128-d to a 512-d L2-normalized embedding.

### 4.2 PAD: `PadEngine.kt` → MiniFASNet V1SE+V2 ensemble

Same OMZ-style manual FloatBuffer/softmax pattern is not guaranteed to carry over — MiniFASNet's input size, channel order, and per-channel normalization must be read from the downloaded ONNX files and cross-checked against `secure-face-access-3ddfa/src/face_access/` PAD preprocessing before porting. The ensemble combines two model outputs (V1SE + V2) into one live-probability decision; the exact combination rule (e.g. average vs. min) must match what the Python reference does, since `config.yaml`'s `uniface.pad_real_threshold: 0.85` is calibrated against that combination, not an arbitrary one Android might invent independently.

### 4.3 Credential storage: `FaceCredentialRepository.kt`

- Embedding dimension: 128 → 512 in all five hardcoded locations.
- `modelHash` in the AES-GCM AAD updates to pin the new ArcFace model, preventing a 512-d template from ever being compared against a stale 128-d one or a different model's embedding space.
- Storage format version increments; the repository must reject reads of the old format rather than silently reinterpret bytes.
- `match()` gains a second-best-margin check (`config.yaml`'s `recognition.second_best_margin: 0.05` is the Python-side precedent): a match is only accepted if the best cosine score exceeds not just the pass threshold but also exceeds the second-closest enrolled identity's score by the margin. This closes a real anti-collision gap that exists in the current code today, independent of which model is used.
- `replace()` gets its first real caller: `FaceEnrollmentController`.

### 4.4 Thresholds: `FacePipelineController.kt`

The hardcoded SFace-tuned thresholds (`.60`, `.55`, `.80`) move out of code and into `MODEL_MANIFEST.json`, read at pipeline construction time. This is necessary because ArcFace's cosine-similarity distribution differs from SFace's, and it also means recalibration (Phase 4) is a data change, not a code change.

### 4.5 Enrollment: `FaceEnrollmentController.kt` (new)

- Triggered only after the ESP32 delivers an authenticated master-PIN administration event over BLE Mesh (existing `*002#` flow from the 2026-08-09 spec — no new authorization surface is introduced).
- Captures 3–8 pose-diverse samples per identity (matching the Python reference's multi-pose enrollment requirement), runs them through the same detect → quality-gate → recognize path used at match time, and calls `FaceCredentialRepository.replace()`.
- Enrollment happens entirely on the RPi4; no template ever leaves the device or crosses into the Python reference system.

### 4.6 Model manifest, build files, and tests

- `models/face/MODEL_MANIFEST.json`: update model filenames, hashes, embedding dimension, and threshold values.
- `models/face/`: replace `sface_2021dec_int8.onnx` and `anti-spoof-mn3.onnx` with the ArcFace and MiniFASNet weights (converted/exported for mobile inference as needed); `yunet_2026may_dynamic.onnx` is untouched.
- `tools/verify_face_models.py`: update to check the new manifest.
- `Android.bp`: update the `java_test_host` `srcs` list to include `ArcFaceRecognizer.kt`, the new PAD engine file(s), and `FaceEnrollmentController.kt`.
- `tests/com/android/smarthome/face/`: update existing suites for the new dimension/threshold/margin behavior; add coverage for the second-best-margin rejection path and the enrollment flow.

## 5. Preserved invariants

Unchanged from the 2026-08-09 spec, restated because this work touches the files that enforce them:

- The ESP32-S3 remains the sole relay/door owner; Android never writes the relay GPIO.
- No raw face frame, embedding, or private key is logged or transmitted; only signed Face Assertions cross the wire, unchanged in format.
- PAD must pass before a Face Assertion can be produced.
- `face_unlock_enabled` and `threshold_calibrated` stay `false` until Phase 4's on-device calibration passes — a green build or passing host tests is not reported as unlock proof.

## 6. AOSP build and RAM configuration

### 6.1 Root cause of prior crashes

`systemd-oomd` is active with `ManagedOOMMemoryPressure=kill` and `ManagedOOMMemoryPressureLimit=50%` scoped to `user@.service`. A build launched from a normal terminal runs inside that slice; when memory pressure crosses 50% for a sustained period, `systemd-oomd` kills the whole cgroup — not the single largest process, and not only build processes. This is the most likely mechanism behind past crashes, distinct from a plain kernel OOM.

Soong's per-process heap caps in this tree (`JavacHeapSize=4096M` hardcoded, `ErrorProneHeapSize=8192M` only if `RUN_ERROR_PRONE=true`, D8/R8 `-JXmx4096M`) mean the risk is many concurrent JVMs aggregating past 14 GiB, not one runaway process. `HighmemParallel()` in `build/soong/ui/build/config.go` already auto-caps the highmem job pool (where `dex2oat` runs) to 1 process when total RAM ≤ 16 GB — this machine already gets that protection automatically; it does not need to be configured.

### 6.2 Mitigation

Run builds inside a transient user scope that opts out of the aggressive oomd policy, and cap ninja parallelism explicitly. The wrapper script lives at `/home/huynn/aosp/source/scripts/build_smarthome.sh` (inside the AOSP tree, since it sources that tree's `envsetup.sh`):

```bash
# /home/huynn/aosp/source/scripts/build_smarthome.sh
set -euo pipefail
cd /home/huynn/aosp/source
source build/envsetup.sh
lunch aosp_rpi4-bp1a-userdebug
m -j"${J:-6}" "${@:-SmartHomeSystem}"
```

Module builds (Phases 0–3), via the wrapper script — always targets `SmartHomeSystem`:

```bash
systemd-run --user --scope \
    -p ManagedOOMMemoryPressure=auto \
    -p ManagedOOMSwap=auto \
    J=8 bash scripts/build_smarthome.sh SmartHomeSystem
```

The one full image build (Phase 5 only) does **not** use the wrapper script — the script's `"${@:-SmartHomeSystem}"` default means it can never omit a target, so the full-image build is invoked directly instead, with no target argument to `m`:

```bash
systemd-run --user --scope \
    -p ManagedOOMMemoryPressure=auto \
    -p ManagedOOMSwap=auto \
    bash -c 'cd /home/huynn/aosp/source && source build/envsetup.sh && lunch aosp_rpi4-bp1a-userdebug && m -j4'
```

- Module builds (`m SmartHomeSystem`): `-j8`.
- The one full image build (`m`, no target): `-j4`, and close Antigravity IDE first (it holds ~4.2 GB of java processes at baseline — roughly 30% of this machine's RAM).
- Do not set `RUN_ERROR_PRONE`. Do not raise `NINJA_HIGHMEM_NUM_JOBS` above Soong's own auto-selected value.
- Do not rely on `USE_CCACHE` changes as part of this design; ccache is present but its configuration is out of scope here — it's a speed optimization, not a crash fix.
- `lunch aosp_rpi4-bp1a-userdebug` is valid even though `AndroidProducts.mk`'s `COMMON_LUNCH_CHOICES` only lists `trunk_staging` variants by name — `bp1a` is a real, separately selectable `TARGET_RELEASE` via `build/release/release_configs/bp1a.textproto`, and it matches the release config the tree was already successfully built with (`BP1A.250505.005`), so selecting it does not force a from-scratch rebuild of the existing `out/`.

### 6.3 Install path

```bash
adb root && adb remount
adb push out/target/product/rpi4/system/priv-app/SmartHomeSystem/SmartHomeSystem.apk \
    /system/priv-app/SmartHomeSystem/
adb shell stop && adb shell start
```

`adb install` must not be used — the app is `privileged: true` with `certificate: "platform"`; installing through the package installer instead of pushing directly into `/system/priv-app` would drop privileged/signature-level permissions.

## 7. Phased delivery

| Phase | Content | Exit condition |
|---|---|---|
| 0 | Move `SmartHomeSystem` under `packages/apps` (already done at `/home/huynn/aosp/source/packages/apps/SmartHomeSystem`); get `m SmartHomeSystem` green against the **current, unmodified** face pipeline first | Soong build succeeds with zero source changes from this design — establishes a known-good baseline before any model swap |
| 1 | Download the 5 UniFace ONNX weights into `secure-face-access-3ddfa/models/uniface_cache/`, verify against `checksums.sha256`, inspect real tensor I/O names/shapes for ArcFace and MiniFASNet | Verified hashes; documented tensor contracts for §4.1/§4.2 |
| 2 | W1 — model swap: `ArcFaceRecognizer.kt`, MiniFASNet PAD engine, `FaceCredentialRepository` v2 (512-d, margin check, modelHash), `MODEL_MANIFEST.json`, `Android.bp`, host tests | `java_test_host` suite green; `m SmartHomeSystem` still green |
| 3 | W2 — on-device enrollment: `FaceEnrollmentController`, wired to the existing master-PIN BLE Mesh gate | Enrollment path has its first real caller of `FaceCredentialRepository.replace()`; device tests cover it |
| 4 | Calibration: capture real OV5647 samples on the RPi4, compare against the Python reference's calibration flow, run a PAD attack matrix (print/replay/mask) on real hardware | Only after this passes may `threshold_calibrated: true`; `face_unlock_enabled` stays `false` until a separate, explicit decision |
| 5 | One full image build (`m`, `-j4`, IDE closed), flash, physical validation | Fingerprint boots on real RPi4 hardware with the new module included |

## 8. Testing

- Host-side (`java_test_host`): recognizer output shape/normalization, credential repository v2 read/write/reject-old-format, margin-check accept/reject cases, threshold loading from manifest.
- Device tests (`tests/com/android/smarthome/face/`): end-to-end detect → recognize → PAD → consensus with the new models, enrollment flow.
- Calibration validation is explicitly a Phase 4 activity against physical hardware, not a unit-test substitute — no phase before Phase 4 claims unlock accuracy.

## 9. Explicitly out of scope for this document

- Any change to `node_rfid_finger_print`, `node_sensor_enviroment`, BLE Mesh vendor opcodes, or the Face Assertion wire format — governed entirely by 2026-08-09.
- Google Sign-In / GMS on the AOSP copy.
- ccache configuration, distributed build caching, or CI.
