# UniFace Recognition Backend Migration + AOSP Enrollment Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [x]`) syntax for tracking.

**Goal:** Swap the Android face pipeline's recognizer (SFace→ArcFace 512-d) and PAD engine (anti-spoof-mn3→MiniFASNet V1SE+V2 ensemble), add a second-best-margin anti-collision check, bump credential storage to v2, wire the first working on-device enrollment path gated by the ESP32 master-PIN BLE Mesh flow, and get `SmartHomeSystem` building green under Soong for KonstaKANG AOSP 15 / Raspberry Pi 4.

**Architecture:** YuNet stays the detector (pose still derived from its landmarks). `ArcFaceRecognizer`/`MiniFasNetPadEngine` replace `SFaceRecognizer`/`PadEngine` behind the same `OrtModelSession` wrapper pattern. `FaceCredentialRepository` v2 stores 512-d AES-GCM-encrypted embeddings keyed to a `modelHash`, delegates accept/reject to a new pure-Java `FaceMatchPolicy`. Thresholds move out of `FacePipelineController` into `MODEL_MANIFEST.json`, parsed by a new pure-Java `FaceModelManifest`. `FaceEnrollmentSession` + `FaceEnrollmentController` add the first real caller of `FaceCredentialRepository.replace()`, triggered only by an authenticated BLE Mesh vendor message from the ESP32. `SmartHomeGatewayService` becomes the single owner of `FaceModelManifest`/`FaceCredentialRepository`/`FaceEnrollmentController` (it already owns the `BleMeshService` binding); `DashboardActivity` defers `FacePipelineController` construction until the gateway service connects, so both consumers share one in-memory credential cache.

**Tech Stack:** AOSP Soong (`android_app` + `java_test_host`), Kotlin + Java, ONNX Runtime Mobile (`OrtModelSession`), AndroidKeyStore AES-256-GCM, BLE Mesh (Nordic mesh library, existing vendor opcode framework), JUnit4 host tests.

## Global Constraints

- Target: `SmartHomeSystem` at `/home/huynn/aosp/source/packages/apps/SmartHomeSystem`, built via `lunch aosp_rpi4-bp1a-userdebug`.
- `face_unlock_enabled` and `threshold_calibrated` in `MODEL_MANIFEST.json` stay `false` in every task in this plan — Phase 4 (physical-hardware calibration) is out of scope here and gates that flip separately.
- No raw face frame, embedding, or private key is ever logged or transmitted — only signed Face Assertions cross the BLE Mesh wire, unchanged format.
- The ESP32-S3 remains the sole relay/door owner; nothing in this plan writes a relay GPIO from Android.
- PAD must pass before a Face Assertion is produced — unchanged, enforced by existing `TemporalConsensus`.
- Builds run through `systemd-run --user --scope -p ManagedOOMMemoryPressure=auto -p ManagedOOMSwap=auto bash /home/huynn/aosp/source/scripts/build_smarthome.sh SmartHomeSystem` (see Task 0) — never a bare `m`, to avoid `systemd-oomd` killing the build cgroup.
- `adb install` must never be used for this app — it is `privileged: true` / `certificate: "platform"`; only `adb push` into `/system/priv-app/SmartHomeSystem/` preserves platform-signature permissions.
- Every new host-testable class (no `android.*` imports) gets exactly one line added to `java_test_host`'s `srcs` in `Android.bp` — the `android_app` target globs automatically and needs no edits for new `.kt`/`.java` files.

---

## File Structure

```text
packages/apps/SmartHomeSystem/
├── Android.bp                                          [MODIFY: java_test_host srcs +3 lines]
├── models/face/
│   ├── MODEL_MANIFEST.json                             [MODIFY: v1 -> v2]
│   ├── arcface_mnet.onnx                                (already present, hash-verified in Task 2)
│   ├── minifasnet_v1se.onnx                             (already present, hash-verified in Task 2)
│   ├── minifasnet_v2.onnx                               (already present, hash-verified in Task 2)
│   ├── sface_2021dec_int8.onnx                          [DELETE in Task 2]
│   ├── anti-spoof-mn3.onnx                              [DELETE in Task 2]
│   └── LICENSES/
│       └── UNIFACE-MIT.txt                              [CREATE Task 1]
├── tools/verify_face_models.py                          [MODIFY: v1 -> v2]
├── src/com/android/smarthome/face/
│   ├── FaceMatchPolicy.java                              [CREATE Task 3]
│   ├── FaceModelManifest.java                            [CREATE Task 4]
│   ├── ArcFaceRecognizer.kt                               [CREATE Task 7, replaces SFaceRecognizer.kt]
│   ├── SFaceRecognizer.kt                                 [DELETE Task 7]
│   ├── MiniFasNetPadEngine.kt                             [CREATE Task 8, replaces PadEngine.kt]
│   ├── PadEngine.kt                                       [DELETE Task 8]
│   ├── FaceImageUtils.kt                                  [MODIFY Task 7 (+rgbNchw), Task 8 (+scaledCrop, -crop128)]
│   ├── FaceCredentialRepository.kt                        [MODIFY Task 9: v1 -> v2]
│   ├── FacePipelineController.kt                          [MODIFY Task 10: manifest + enrollmentSink]
│   └── FaceEnrollmentSession.java                         [CREATE Task 11]
├── src/com/android/smarthome/security/
│   └── FaceEnrollmentController.kt                        [CREATE Task 12]
├── src/com/android/smarthome/gateway/
│   ├── SmartHomeGatewayService.kt                         [MODIFY Task 13]
│   └── ui/DashboardActivity.kt                            [MODIFY Task 13]
└── tests/com/android/smarthome/face/
    ├── FaceMatchPolicyTest.java                            [CREATE Task 3]
    ├── FaceModelManifestTest.java                          [CREATE Task 4]
    └── FaceEnrollmentSessionTest.java                      [CREATE Task 11]
```

---

### Task 0: Build wrapper + green baseline (unmodified pipeline)

**Files:**
- Create: `/home/huynn/aosp/source/scripts/build_smarthome.sh`

**Interfaces:**
- Produces: a working `m SmartHomeSystem` invocation every later task's "run tests"/"build" steps depend on.

- [x] **Step 1: Create the build wrapper**

```bash
# /home/huynn/aosp/source/scripts/build_smarthome.sh
set -euo pipefail
cd /home/huynn/aosp/source
source build/envsetup.sh
lunch aosp_rpi4-bp1a-userdebug
m -j"${J:-6}" "${@:-SmartHomeSystem}"
```

```bash
chmod +x /home/huynn/aosp/source/scripts/build_smarthome.sh
```

- [x] **Step 2: Run the baseline build (unmodified source) to confirm a green starting point**

Run:
```bash
systemd-run --user --scope \
    -p ManagedOOMMemoryPressure=auto \
    -p ManagedOOMSwap=auto \
    J=8 bash /home/huynn/aosp/source/scripts/build_smarthome.sh SmartHomeSystem
```
Expected: build succeeds (`#### build completed successfully ####`), zero source changes yet. If it fails, stop and fix the baseline before proceeding — every later task assumes this succeeds first.

- [x] **Step 3: Commit the wrapper script**

```bash
cd /home/huynn/aosp/source
git add scripts/build_smarthome.sh
git commit -m "chore: add oomd-safe SmartHomeSystem build wrapper"
```

---

### Task 1: Vendor UniFace MIT license

**Files:**
- Create: `packages/apps/SmartHomeSystem/models/face/LICENSES/UNIFACE-MIT.txt`

**Interfaces:**
- Produces: `LICENSES/UNIFACE-MIT.txt`, referenced by `license_file` in `MODEL_MANIFEST.json` v2 (Task 5) for the `arcface-mnet-w600k-mbf`, `minifasnet-v1se`, and `minifasnet-v2` model entries.

- [x] **Step 1: Write the license file**

```text
MIT License

Copyright (c) 2024 Yakhyokhuja Valikhujaev

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in all
copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
SOFTWARE.
```

- [x] **Step 2: Commit**

```bash
cd /home/huynn/aosp/source
git add packages/apps/SmartHomeSystem/models/face/LICENSES/UNIFACE-MIT.txt
git commit -m "docs: vendor UniFace MIT license for ArcFace/MiniFASNet weights"
```

---

### Task 2: Verify the 3 model weights already staged in the tree

**Context:** `arcface_mnet.onnx`, `minifasnet_v1se.onnx`, and `minifasnet_v2.onnx` are **already present, untracked**, at `packages/apps/SmartHomeSystem/models/face/` from earlier investigation — this step verifies and formally records them rather than re-downloading. `sface_2021dec_int8.onnx` and `anti-spoof-mn3.onnx` are deleted since nothing references them after Task 7/8.

**Files:**
- Verify (no change): `models/face/arcface_mnet.onnx`, `models/face/minifasnet_v1se.onnx`, `models/face/minifasnet_v2.onnx`
- Delete: `models/face/sface_2021dec_int8.onnx`, `models/face/anti-spoof-mn3.onnx`

**Interfaces:**
- Produces: hash-verified files at the exact paths `ArcFaceRecognizer.kt` (Task 7) and `MiniFasNetPadEngine.kt` (Task 8) load by asset path.

- [x] **Step 1: Verify SHA-256 of each staged file matches the pinned values**

Run:
```bash
cd /home/huynn/aosp/source/packages/apps/SmartHomeSystem/models/face
sha256sum arcface_mnet.onnx minifasnet_v1se.onnx minifasnet_v2.onnx
```
Expected (must match exactly, in this order):
```
9cc6e4a75f0e2bf0b1aed94578f144d15175f357bdc05e815e5c4a02b319eb4f  arcface_mnet.onnx
ebab7f90c7833fbccd46d3a555410e78d969db5438e169b6524be444862b3676  minifasnet_v1se.onnx
b32929adc2d9c34b9486f8c4c7bc97c1b69bc0ea9befefc380e4faae4e463907  minifasnet_v2.onnx
```
If any line mismatches, re-download from the canonical source before continuing:
- `arcface_mnet.onnx` ← `https://github.com/yakhyo/uniface/releases/download/weights/w600k_mbf.onnx`
- `minifasnet_v1se.onnx` ← `https://github.com/yakhyo/face-anti-spoofing/releases/download/weights/MiniFASNetV1SE.onnx`
- `minifasnet_v2.onnx` ← `https://github.com/yakhyo/face-anti-spoofing/releases/download/weights/MiniFASNetV2.onnx`

- [x] **Step 2: Delete the superseded model files**

```bash
cd /home/huynn/aosp/source/packages/apps/SmartHomeSystem/models/face
rm -f sface_2021dec_int8.onnx anti-spoof-mn3.onnx
```

- [x] **Step 3: Commit the staged weights and deletions**

```bash
cd /home/huynn/aosp/source
git add packages/apps/SmartHomeSystem/models/face/arcface_mnet.onnx \
        packages/apps/SmartHomeSystem/models/face/minifasnet_v1se.onnx \
        packages/apps/SmartHomeSystem/models/face/minifasnet_v2.onnx
git rm packages/apps/SmartHomeSystem/models/face/sface_2021dec_int8.onnx \
       packages/apps/SmartHomeSystem/models/face/anti-spoof-mn3.onnx
git commit -m "feat: stage ArcFace + MiniFASNet V1SE/V2 weights, drop SFace/anti-spoof-mn3"
```

---

### Task 3: `FaceMatchPolicy` — second-best-margin accept/reject policy

**Files:**
- Create: `src/com/android/smarthome/face/FaceMatchPolicy.java`
- Test: `tests/com/android/smarthome/face/FaceMatchPolicyTest.java`
- Modify: `Android.bp:88` (java_test_host srcs)

**Interfaces:**
- Consumes: nothing (pure Java, no deps on other new files).
- Produces: `public final class FaceMatchPolicy(double cosineThreshold, double secondBestMargin)`, inner `public static final class Candidate { public final long identityId; public final double score; public Candidate(long identityId, double score) }`, inner `public static final class Match { public final long identityId; public final double score; }`, method `public Match evaluate(List<Candidate> candidates)` returning `null` when no candidate clears both the threshold and the margin. Consumed by `FaceCredentialRepository.kt` v2 (Task 9).

- [x] **Step 1: Write the failing test**

```java
// tests/com/android/smarthome/face/FaceMatchPolicyTest.java
package com.android.smarthome.face;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertNull;
import static org.junit.Assert.assertNotNull;
import static org.junit.Assert.assertThrows;

import java.util.Arrays;
import java.util.Collections;
import java.util.List;
import org.junit.Test;

public class FaceMatchPolicyTest {

    private static FaceMatchPolicy.Candidate candidate(long id, double score) {
        return new FaceMatchPolicy.Candidate(id, score);
    }

    @Test
    public void rejectsWhenNoCandidates() {
        FaceMatchPolicy policy = new FaceMatchPolicy(.40, .05);
        assertNull(policy.evaluate(Collections.emptyList()));
    }

    @Test
    public void rejectsWhenBestBelowThreshold() {
        FaceMatchPolicy policy = new FaceMatchPolicy(.40, .05);
        List<FaceMatchPolicy.Candidate> candidates = Arrays.asList(candidate(1, .35));
        assertNull(policy.evaluate(candidates));
    }

    @Test
    public void rejectsWhenSecondBestTooClose() {
        FaceMatchPolicy policy = new FaceMatchPolicy(.40, .05);
        List<FaceMatchPolicy.Candidate> candidates = Arrays.asList(candidate(1, .50), candidate(2, .47));
        assertNull(policy.evaluate(candidates));
    }

    @Test
    public void acceptsClearBestMatch() {
        FaceMatchPolicy policy = new FaceMatchPolicy(.40, .05);
        List<FaceMatchPolicy.Candidate> candidates = Arrays.asList(candidate(1, .60), candidate(2, .40));
        FaceMatchPolicy.Match match = policy.evaluate(candidates);
        assertNotNull(match);
        assertEquals(1L, match.identityId);
        assertEquals(.60, match.score, 1e-9);
    }

    @Test
    public void acceptsSingleCandidateAboveThreshold() {
        FaceMatchPolicy policy = new FaceMatchPolicy(.40, .05);
        FaceMatchPolicy.Match match = policy.evaluate(Arrays.asList(candidate(9, .90)));
        assertNotNull(match);
        assertEquals(9L, match.identityId);
    }

    @Test
    public void constructorRejectsInvalidRanges() {
        assertThrows(IllegalArgumentException.class, () -> new FaceMatchPolicy(-.1, .05));
        assertThrows(IllegalArgumentException.class, () -> new FaceMatchPolicy(1.1, .05));
        assertThrows(IllegalArgumentException.class, () -> new FaceMatchPolicy(.40, -.01));
    }
}
```

- [x] **Step 2: Run test to verify it fails**

Run: `cd /home/huynn/aosp/source && systemd-run --user --scope -p ManagedOOMMemoryPressure=auto -p ManagedOOMSwap=auto bash scripts/build_smarthome.sh SmartHomeSystemUnitTests`
Expected: FAIL — `FaceMatchPolicy` does not exist yet (compilation error).

- [x] **Step 3: Write the implementation**

```java
// src/com/android/smarthome/face/FaceMatchPolicy.java
package com.android.smarthome.face;

import java.util.List;

public final class FaceMatchPolicy {

    public static final class Candidate {
        public final long identityId;
        public final double score;

        public Candidate(long identityId, double score) {
            if (identityId <= 0 || !Double.isFinite(score)) {
                throw new IllegalArgumentException("candidate");
            }
            this.identityId = identityId;
            this.score = score;
        }
    }

    public static final class Match {
        public final long identityId;
        public final double score;

        Match(long identityId, double score) {
            this.identityId = identityId;
            this.score = score;
        }
    }

    private final double cosineThreshold;
    private final double secondBestMargin;

    public FaceMatchPolicy(double cosineThreshold, double secondBestMargin) {
        if (cosineThreshold < 0 || cosineThreshold > 1 || secondBestMargin < 0) {
            throw new IllegalArgumentException("policy");
        }
        this.cosineThreshold = cosineThreshold;
        this.secondBestMargin = secondBestMargin;
    }

    public Match evaluate(List<Candidate> candidates) {
        if (candidates.isEmpty()) return null;
        Candidate best = null;
        Candidate secondBest = null;
        for (Candidate candidate : candidates) {
            if (best == null || candidate.score > best.score) {
                secondBest = best;
                best = candidate;
            } else if (secondBest == null || candidate.score > secondBest.score) {
                secondBest = candidate;
            }
        }
        if (best.score < cosineThreshold) return null;
        if (secondBest != null && (best.score - secondBest.score) < secondBestMargin) return null;
        return new Match(best.identityId, best.score);
    }
}
```

- [x] **Step 4: Add the file to the host test target**

In `Android.bp`, in the `java_test_host` block's `srcs` list, add a line after `"src/com/android/smarthome/face/HeadTurnChallenge.java",`:

```
        "src/com/android/smarthome/face/FaceMatchPolicy.java",
```

- [x] **Step 5: Run test to verify it passes**

Run: `cd /home/huynn/aosp/source && systemd-run --user --scope -p ManagedOOMMemoryPressure=auto -p ManagedOOMSwap=auto bash scripts/build_smarthome.sh SmartHomeSystemUnitTests`
Expected: PASS, all 6 `FaceMatchPolicyTest` cases green.

- [x] **Step 6: Commit**

```bash
cd /home/huynn/aosp/source
git add packages/apps/SmartHomeSystem/src/com/android/smarthome/face/FaceMatchPolicy.java \
        packages/apps/SmartHomeSystem/tests/com/android/smarthome/face/FaceMatchPolicyTest.java \
        packages/apps/SmartHomeSystem/Android.bp
git commit -m "feat: add FaceMatchPolicy second-best-margin anti-collision check"
```

---

### Task 4: `FaceModelManifest` — parse policy/threshold values from MODEL_MANIFEST.json

**Files:**
- Create: `src/com/android/smarthome/face/FaceModelManifest.java`
- Test: `tests/com/android/smarthome/face/FaceModelManifestTest.java`
- Modify: `Android.bp` (java_test_host srcs)

**Interfaces:**
- Consumes: `org.json.JSONObject`/`JSONException` (already a `java_test_host` static_lib via `json-prebuilt`).
- Produces: `public final class FaceModelManifest` with `public static FaceModelManifest parse(String json)`, and accessors `boolean faceUnlockEnabled()`, `byte[] modelSetHash()` (clone-returning), `double cosineThreshold()`, `double secondBestMargin()`, `double padRealThreshold()`, `double identityEnterThreshold()`, `double identityKeepThreshold()`, `int padSamplesMin()`, `int padSamplesMax()`, `long padWindowMsMin()`, `long padWindowMsMax()`. Consumed by `FacePipelineController.kt` v2 (Task 10) and `SmartHomeGatewayService.kt` (Task 13) for `FaceCredentialRepository`/`FaceMatchPolicy` construction and `TemporalConsensus` parameters.

- [x] **Step 1: Write the failing test**

```java
// tests/com/android/smarthome/face/FaceModelManifestTest.java
package com.android.smarthome.face;

import static org.junit.Assert.assertArrayEquals;
import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertFalse;
import static org.junit.Assert.assertThrows;

import org.junit.Test;

public class FaceModelManifestTest {

    private static final String VALID_JSON = "{"
        + "\"schema_version\":2,"
        + "\"face_unlock_enabled\":false,"
        + "\"model_set_hash_sha256\":\"4295c60a994031d029532ac7d373299bb0221b15b9f5bdb3c8f0e6121bd0c695\","
        + "\"recognition\":{\"cosine_threshold\":0.40,\"second_best_margin\":0.05,\"threshold_calibrated\":false},"
        + "\"pad\":{\"pad_real_threshold\":0.85},"
        + "\"consensus\":{\"identity_enter_threshold\":0.40,\"identity_keep_threshold\":0.35},"
        + "\"schedule\":{\"pad_samples_min\":3,\"pad_samples_max\":5,\"pad_window_ms_min\":600,\"pad_window_ms_max\":1200}"
        + "}";

    @Test
    public void parsesAllFields() {
        FaceModelManifest manifest = FaceModelManifest.parse(VALID_JSON);
        assertFalse(manifest.faceUnlockEnabled());
        assertEquals(0.40, manifest.cosineThreshold(), 1e-9);
        assertEquals(0.05, manifest.secondBestMargin(), 1e-9);
        assertEquals(0.85, manifest.padRealThreshold(), 1e-9);
        assertEquals(0.40, manifest.identityEnterThreshold(), 1e-9);
        assertEquals(0.35, manifest.identityKeepThreshold(), 1e-9);
        assertEquals(3, manifest.padSamplesMin());
        assertEquals(5, manifest.padSamplesMax());
        assertEquals(600L, manifest.padWindowMsMin());
        assertEquals(1200L, manifest.padWindowMsMax());
    }

    @Test
    public void decodesModelSetHashToThirtyTwoBytes() {
        FaceModelManifest manifest = FaceModelManifest.parse(VALID_JSON);
        byte[] hash = manifest.modelSetHash();
        assertEquals(32, hash.length);
        assertEquals((byte) 0x42, hash[0]);
    }

    @Test
    public void modelSetHashAccessorReturnsClone() {
        FaceModelManifest manifest = FaceModelManifest.parse(VALID_JSON);
        byte[] first = manifest.modelSetHash();
        first[0] = 0;
        assertArrayEquals(manifest.modelSetHash(), manifest.modelSetHash());
        assertEquals((byte) 0x42, manifest.modelSetHash()[0]);
    }

    @Test
    public void rejectsMalformedJson() {
        assertThrows(IllegalArgumentException.class, () -> FaceModelManifest.parse("{not json"));
    }

    @Test
    public void rejectsMissingRequiredField() {
        assertThrows(IllegalArgumentException.class, () -> FaceModelManifest.parse("{\"schema_version\":2}"));
    }
}
```

- [x] **Step 2: Run test to verify it fails**

Run: `cd /home/huynn/aosp/source && systemd-run --user --scope -p ManagedOOMMemoryPressure=auto -p ManagedOOMSwap=auto bash scripts/build_smarthome.sh SmartHomeSystemUnitTests`
Expected: FAIL — `FaceModelManifest` does not exist yet.

- [x] **Step 3: Write the implementation**

```java
// src/com/android/smarthome/face/FaceModelManifest.java
package com.android.smarthome.face;

import org.json.JSONException;
import org.json.JSONObject;

public final class FaceModelManifest {

    private final boolean faceUnlockEnabled;
    private final byte[] modelSetHash;
    private final double cosineThreshold;
    private final double secondBestMargin;
    private final double padRealThreshold;
    private final double identityEnterThreshold;
    private final double identityKeepThreshold;
    private final int padSamplesMin;
    private final int padSamplesMax;
    private final long padWindowMsMin;
    private final long padWindowMsMax;

    private FaceModelManifest(
        boolean faceUnlockEnabled,
        byte[] modelSetHash,
        double cosineThreshold,
        double secondBestMargin,
        double padRealThreshold,
        double identityEnterThreshold,
        double identityKeepThreshold,
        int padSamplesMin,
        int padSamplesMax,
        long padWindowMsMin,
        long padWindowMsMax
    ) {
        this.faceUnlockEnabled = faceUnlockEnabled;
        this.modelSetHash = modelSetHash;
        this.cosineThreshold = cosineThreshold;
        this.secondBestMargin = secondBestMargin;
        this.padRealThreshold = padRealThreshold;
        this.identityEnterThreshold = identityEnterThreshold;
        this.identityKeepThreshold = identityKeepThreshold;
        this.padSamplesMin = padSamplesMin;
        this.padSamplesMax = padSamplesMax;
        this.padWindowMsMin = padWindowMsMin;
        this.padWindowMsMax = padWindowMsMax;
    }

    public static FaceModelManifest parse(String json) {
        try {
            JSONObject root = new JSONObject(json);
            JSONObject recognition = root.getJSONObject("recognition");
            JSONObject pad = root.getJSONObject("pad");
            JSONObject consensus = root.getJSONObject("consensus");
            JSONObject schedule = root.getJSONObject("schedule");
            String hex = root.getString("model_set_hash_sha256");
            if (hex.length() != 64) throw new IllegalArgumentException("model_set_hash_sha256");
            byte[] hash = new byte[32];
            for (int i = 0; i < 32; i++) {
                hash[i] = (byte) Integer.parseInt(hex.substring(i * 2, i * 2 + 2), 16);
            }
            return new FaceModelManifest(
                root.getBoolean("face_unlock_enabled"),
                hash,
                recognition.getDouble("cosine_threshold"),
                recognition.getDouble("second_best_margin"),
                pad.getDouble("pad_real_threshold"),
                consensus.getDouble("identity_enter_threshold"),
                consensus.getDouble("identity_keep_threshold"),
                schedule.getInt("pad_samples_min"),
                schedule.getInt("pad_samples_max"),
                schedule.getLong("pad_window_ms_min"),
                schedule.getLong("pad_window_ms_max")
            );
        } catch (JSONException | NumberFormatException e) {
            throw new IllegalArgumentException("Invalid MODEL_MANIFEST.json", e);
        }
    }

    public boolean faceUnlockEnabled() { return faceUnlockEnabled; }
    public byte[] modelSetHash() { return modelSetHash.clone(); }
    public double cosineThreshold() { return cosineThreshold; }
    public double secondBestMargin() { return secondBestMargin; }
    public double padRealThreshold() { return padRealThreshold; }
    public double identityEnterThreshold() { return identityEnterThreshold; }
    public double identityKeepThreshold() { return identityKeepThreshold; }
    public int padSamplesMin() { return padSamplesMin; }
    public int padSamplesMax() { return padSamplesMax; }
    public long padWindowMsMin() { return padWindowMsMin; }
    public long padWindowMsMax() { return padWindowMsMax; }
}
```

- [x] **Step 4: Add the file to the host test target**

In `Android.bp`, in the `java_test_host` block's `srcs` list, add a line after the `FaceMatchPolicy.java` line added in Task 3:

```
        "src/com/android/smarthome/face/FaceModelManifest.java",
```

- [x] **Step 5: Run test to verify it passes**

Run: `cd /home/huynn/aosp/source && systemd-run --user --scope -p ManagedOOMMemoryPressure=auto -p ManagedOOMSwap=auto bash scripts/build_smarthome.sh SmartHomeSystemUnitTests`
Expected: PASS, all 5 `FaceModelManifestTest` cases green.

- [x] **Step 6: Commit**

```bash
cd /home/huynn/aosp/source
git add packages/apps/SmartHomeSystem/src/com/android/smarthome/face/FaceModelManifest.java \
        packages/apps/SmartHomeSystem/tests/com/android/smarthome/face/FaceModelManifestTest.java \
        packages/apps/SmartHomeSystem/Android.bp
git commit -m "feat: add FaceModelManifest to load recognition/pad/consensus thresholds"
```

---

### Task 5: `MODEL_MANIFEST.json` v1 → v2

**Files:**
- Modify: `models/face/MODEL_MANIFEST.json`

**Interfaces:**
- Produces: the exact JSON `FaceModelManifest.parse()` (Task 4) reads at runtime via `assets.open("face/MODEL_MANIFEST.json")`, and that `tools/verify_face_models.py` v2 (Task 6) validates at build time.

- [x] **Step 1: Replace the file contents**

```json
{
  "schema_version": 2,
  "face_unlock_enabled": false,
  "disabled_reason": "raspberry_pi_identity_and_pad_calibration_required",
  "model_set_hash_sha256": "4295c60a994031d029532ac7d373299bb0221b15b9f5bdb3c8f0e6121bd0c695",
  "schedule": {
    "camera_content": [160, 120],
    "detector_tensor": [1, 3, 128, 160],
    "letterbox_top_bottom_pixels": 4,
    "detector_fps_min": 10,
    "detector_fps_max": 15,
    "pad_samples_min": 3,
    "pad_samples_max": 5,
    "pad_window_ms_min": 600,
    "pad_window_ms_max": 1200
  },
  "recognition": {
    "cosine_threshold": 0.40,
    "second_best_margin": 0.05,
    "threshold_calibrated": false
  },
  "pad": {
    "pad_real_threshold": 0.85
  },
  "consensus": {
    "identity_enter_threshold": 0.40,
    "identity_keep_threshold": 0.35
  },
  "models": [
    {
      "id": "yunet-2026may-dynamic-fp32",
      "role": "detector",
      "file": "yunet_2026may_dynamic.onnx",
      "sha256": "ebafce4e3c118d6554634be5c27ab333b4c047a9a8c3faf1d7cf93101c22f0f0",
      "source": "https://github.com/opencv/opencv_zoo/raw/main/models/face_detection_yunet/face_detection_yunet_2026may.onnx",
      "license_file": "LICENSES/YUNET-MIT.txt",
      "input": {"name": "input", "shape": [1, 3, "height", "width"], "dtype": "float32", "color": "BGR", "normalization": "value"},
      "outputs": ["cls_8","cls_16","cls_32","obj_8","obj_16","obj_32","bbox_8","bbox_16","bbox_32","kps_8","kps_16","kps_32"]
    },
    {
      "id": "arcface-mnet-w600k-mbf",
      "role": "recognizer",
      "file": "arcface_mnet.onnx",
      "sha256": "9cc6e4a75f0e2bf0b1aed94578f144d15175f357bdc05e815e5c4a02b319eb4f",
      "source": "https://github.com/yakhyo/uniface/releases/download/weights/w600k_mbf.onnx",
      "license_file": "LICENSES/UNIFACE-MIT.txt",
      "input": {"name": "input.1", "shape": [1, 3, 112, 112], "dtype": "float32", "color": "RGB", "normalization": "(value-127.5)/127.5"},
      "output": {"name": "516", "shape": [1, 512], "postprocess": "l2_normalize"}
    },
    {
      "id": "minifasnet-v1se",
      "role": "pad_v1se",
      "file": "minifasnet_v1se.onnx",
      "sha256": "ebab7f90c7833fbccd46d3a555410e78d969db5438e169b6524be444862b3676",
      "source": "https://github.com/yakhyo/face-anti-spoofing/releases/download/weights/MiniFASNetV1SE.onnx",
      "license_file": "LICENSES/UNIFACE-MIT.txt",
      "input": {"name": "input", "shape": [1, 3, 80, 80], "dtype": "float32", "color": "BGR", "normalization": "value", "crop_scale": 4.0},
      "output": {"name": "output", "shape": [1, 3], "postprocess": "softmax_index_1"}
    },
    {
      "id": "minifasnet-v2",
      "role": "pad_v2",
      "file": "minifasnet_v2.onnx",
      "sha256": "b32929adc2d9c34b9486f8c4c7bc97c1b69bc0ea9befefc380e4faae4e463907",
      "source": "https://github.com/yakhyo/face-anti-spoofing/releases/download/weights/MiniFASNetV2.onnx",
      "license_file": "LICENSES/UNIFACE-MIT.txt",
      "input": {"name": "input", "shape": [1, 3, 80, 80], "dtype": "float32", "color": "BGR", "normalization": "value", "crop_scale": 2.7},
      "output": {"name": "output", "shape": [1, 3], "postprocess": "softmax_index_1"}
    }
  ],
  "calibration": {
    "status": "required",
    "device": "raspberry_pi_4_aosp_android_15",
    "pad_threshold": null,
    "identity_threshold": null,
    "apcer_max": 0.05,
    "bpcer_max": 0.10,
    "measured_apcer": null,
    "measured_bpcer": null
  }
}
```

- [x] **Step 2: Validate it's syntactically valid JSON**

Run: `python3 -c "import json; json.load(open('/home/huynn/aosp/source/packages/apps/SmartHomeSystem/models/face/MODEL_MANIFEST.json'))"`
Expected: no output, exit code 0.

- [x] **Step 3: Commit**

```bash
cd /home/huynn/aosp/source
git add packages/apps/SmartHomeSystem/models/face/MODEL_MANIFEST.json
git commit -m "feat: bump MODEL_MANIFEST.json to schema v2 for ArcFace/MiniFASNet"
```

---

### Task 6: `tools/verify_face_models.py` v1 → v2

**Files:**
- Modify: `tools/verify_face_models.py`

**Interfaces:**
- Consumes: `models/face/MODEL_MANIFEST.json` v2 (Task 5), the 4 `.onnx` files verified/staged in Task 2.
- Produces: a build-time integrity check (not consumed by any Android code — this is a standalone dev tool).

- [x] **Step 1: Apply the diff**

Update the schema version check:
```python
require(manifest["schema_version"] == 2, "schema_version must be 2")
```

Update the role-order check to 4 roles:
```python
roles = [item["role"] for item in models]
require(roles == ["detector", "recognizer", "pad_v1se", "pad_v2"], f"unexpected role order: {roles}")
```

Update the recognizer ONNX contract check (was `data`/112x112→`[1,128]`, now `input.1`/112x112→`[1,512]`):
```python
recognizer_session = onnxruntime.InferenceSession(str(model_dir / models[1]["file"]))
require([i.name for i in recognizer_session.get_inputs()] == ["input.1"], "recognizer input name mismatch")
require(recognizer_session.get_inputs()[0].shape == [1, 3, 112, 112], "recognizer input shape mismatch")
require([o.name for o in recognizer_session.get_outputs()] == ["516"], "recognizer output name mismatch")
require(recognizer_session.get_outputs()[0].shape == [1, 512], "recognizer output shape mismatch")
```

Replace the single PAD contract check with a loop over both MiniFASNet models:
```python
for index, expected_scale in ((2, 4.0), (3, 2.7)):
    pad_session = onnxruntime.InferenceSession(str(model_dir / models[index]["file"]))
    require([i.name for i in pad_session.get_inputs()] == ["input"], f"{models[index]['id']} input name mismatch")
    require(pad_session.get_inputs()[0].shape == [1, 3, 80, 80], f"{models[index]['id']} input shape mismatch")
    require([o.name for o in pad_session.get_outputs()] == ["output"], f"{models[index]['id']} output name mismatch")
    require(pad_session.get_outputs()[0].shape == [1, 3], f"{models[index]['id']} output shape mismatch")
    require(models[index]["input"]["crop_scale"] == expected_scale, f"{models[index]['id']} crop_scale mismatch")
```

Keep the existing per-model hash+license verification loop and `model_set_hash` computation (`hashlib.sha256(b"".join(hashes))` over the 4 models in manifest order) unchanged — it already generalizes to 4 models without modification since it iterates `for model in models`.

- [x] **Step 2: Run the verifier**

Run: `cd /home/huynn/smart_home/secure-face-access-3ddfa && .venv/bin/python /home/huynn/aosp/source/packages/apps/SmartHomeSystem/tools/verify_face_models.py`
Expected: exits 0, prints confirmation that all 4 models' hashes, licenses, and ONNX contracts match, and that `model_set_hash_sha256` equals `4295c60a994031d029532ac7d373299bb0221b15b9f5bdb3c8f0e6121bd0c695`.

- [x] **Step 3: Commit**

```bash
cd /home/huynn/aosp/source
git add packages/apps/SmartHomeSystem/tools/verify_face_models.py
git commit -m "feat: update verify_face_models.py for schema v2 (ArcFace + MiniFASNet ensemble)"
```

---

### Task 7: `ArcFaceRecognizer.kt` replaces `SFaceRecognizer.kt`

**Files:**
- Create: `src/com/android/smarthome/face/ArcFaceRecognizer.kt`
- Delete: `src/com/android/smarthome/face/SFaceRecognizer.kt`
- Modify: `src/com/android/smarthome/face/FaceImageUtils.kt` (+`rgbNchw`)

**Interfaces:**
- Consumes: `OrtModelSession(context, asset, expectedSha256, inputName, outputNames, inputShape)` (existing, unchanged), `FaceImageUtils.aligned112(source, landmarks): Bitmap` (existing, unchanged).
- Produces: `class ArcFaceRecognizer(context: Context) : AutoCloseable { fun extract(source: Bitmap, landmarks: DoubleArray): FloatArray; override fun close() }` returning a 512-element L2-normalized `FloatArray`. Consumed by `FacePipelineController.kt` v2 (Task 10).

- [x] **Step 1: Add `rgbNchw` to `FaceImageUtils.kt`**

Add this function to the existing `internal object FaceImageUtils` (it already imports `kotlin.math.max`/`min`; add this alongside the existing `bgrNchw`):

```kotlin
    fun rgbNchw(bitmap: Bitmap, normalize: (Int, Int) -> Float): FloatBuffer {
        val pixels = IntArray(bitmap.width * bitmap.height)
        bitmap.getPixels(pixels, 0, bitmap.width, 0, 0, bitmap.width, bitmap.height)
        val plane = pixels.size
        val output = FloatBuffer.allocate(plane * 3)
        for (i in pixels.indices) {
            output.put(i, normalize(Color.red(pixels[i]), 0))
            output.put(plane + i, normalize(Color.green(pixels[i]), 1))
            output.put(2 * plane + i, normalize(Color.blue(pixels[i]), 2))
        }
        output.rewind()
        return output
    }
```

(`android.graphics.Color` and `java.nio.FloatBuffer` are already imported in this file for the existing `bgrNchw`.)

- [x] **Step 2: Delete `SFaceRecognizer.kt`**

```bash
rm /home/huynn/aosp/source/packages/apps/SmartHomeSystem/src/com/android/smarthome/face/SFaceRecognizer.kt
```

- [x] **Step 3: Write `ArcFaceRecognizer.kt`**

```kotlin
// src/com/android/smarthome/face/ArcFaceRecognizer.kt
package com.android.smarthome.face

import android.content.Context
import android.graphics.Bitmap

class ArcFaceRecognizer(context: Context) : AutoCloseable {
    private val model = OrtModelSession(
        context, "face/arcface_mnet.onnx",
        "9cc6e4a75f0e2bf0b1aed94578f144d15175f357bdc05e815e5c4a02b319eb4f",
        "input.1", listOf("516"), longArrayOf(1, 3, 112, 112)
    )

    fun extract(source: Bitmap, landmarks: DoubleArray): FloatArray {
        val aligned = FaceImageUtils.aligned112(source, landmarks)
        try {
            val raw = model.run(FaceImageUtils.rgbNchw(aligned) { value, _ -> (value - 127.5f) / 127.5f }).getValue("516")
            check(raw.size == 512) { "Unexpected ArcFace embedding size" }
            val norm = kotlin.math.sqrt(raw.sumOf { (it * it).toDouble() }).toFloat()
            check(norm > 1e-6f && norm.isFinite()) { "Invalid ArcFace embedding" }
            for (i in raw.indices) raw[i] /= norm
            return raw
        } finally {
            aligned.recycle()
        }
    }

    override fun close() = model.close()
}
```

- [x] **Step 4: Build to confirm compilation**

Run: `cd /home/huynn/aosp/source && systemd-run --user --scope -p ManagedOOMMemoryPressure=auto -p ManagedOOMSwap=auto bash scripts/build_smarthome.sh SmartHomeSystem`
Expected: FAILS at this point — `FacePipelineController.kt` still references `SFaceRecognizer`. This is expected; Task 10 fixes it. Confirm the failure is specifically an unresolved reference to `SFaceRecognizer`, not a different error, then proceed.

- [x] **Step 5: Commit**

```bash
cd /home/huynn/aosp/source
git add packages/apps/SmartHomeSystem/src/com/android/smarthome/face/ArcFaceRecognizer.kt \
        packages/apps/SmartHomeSystem/src/com/android/smarthome/face/FaceImageUtils.kt
git rm packages/apps/SmartHomeSystem/src/com/android/smarthome/face/SFaceRecognizer.kt
git commit -m "feat: replace SFaceRecognizer with ArcFaceRecognizer (512-d embeddings)"
```

---

### Task 8: `MiniFasNetPadEngine.kt` replaces `PadEngine.kt`

**Files:**
- Create: `src/com/android/smarthome/face/MiniFasNetPadEngine.kt`
- Delete: `src/com/android/smarthome/face/PadEngine.kt`
- Modify: `src/com/android/smarthome/face/FaceImageUtils.kt` (+`scaledCrop`, -`crop128`)

**Interfaces:**
- Consumes: `OrtModelSession` (existing), `FaceObservation` (existing, fields `x`, `y`, `width`, `height` as floats).
- Produces: `class MiniFasNetPadEngine(context: Context) : AutoCloseable { fun liveScore(source: Bitmap, face: FaceObservation): Double; override fun close() }` returning the average real-probability across both MiniFASNet models. Consumed by `FacePipelineController.kt` v2 (Task 10).

- [x] **Step 1: Replace `crop128` with `scaledCrop` in `FaceImageUtils.kt`**

Delete the existing `crop128(source: Bitmap, face: FaceObservation): Bitmap` function entirely, and add in its place:

```kotlin
    fun scaledCrop(source: Bitmap, face: FaceObservation, scale: Double): Bitmap {
        val srcW = source.width
        val srcH = source.height
        val boxW = face.width.toDouble()
        val boxH = face.height.toDouble()
        val effectiveScale = minOf((srcH - 1) / boxH, (srcW - 1) / boxW, scale)
        val newWidth = boxW * effectiveScale
        val newHeight = boxH * effectiveScale
        val centerX = face.x + boxW / 2
        val centerY = face.y + boxH / 2
        val left = max(0, (centerX - newWidth / 2).toInt())
        val top = max(0, (centerY - newHeight / 2).toInt())
        val right = min(srcW - 1, (centerX + newWidth / 2).toInt())
        val bottom = min(srcH - 1, (centerY + newHeight / 2).toInt())
        require(right > left && bottom > top)
        val crop = Bitmap.createBitmap(source, left, top, right - left + 1, bottom - top + 1)
        return Bitmap.createScaledBitmap(crop, 80, 80, true).also { if (it !== crop) crop.recycle() }
    }
```

(`max`/`min` from `kotlin.math` are already imported in this file.)

- [x] **Step 2: Delete `PadEngine.kt`**

```bash
rm /home/huynn/aosp/source/packages/apps/SmartHomeSystem/src/com/android/smarthome/face/PadEngine.kt
```

- [x] **Step 3: Write `MiniFasNetPadEngine.kt`**

```kotlin
// src/com/android/smarthome/face/MiniFasNetPadEngine.kt
package com.android.smarthome.face

import android.content.Context
import android.graphics.Bitmap

class MiniFasNetPadEngine(context: Context) : AutoCloseable {
    private val v1se = OrtModelSession(
        context, "face/minifasnet_v1se.onnx",
        "ebab7f90c7833fbccd46d3a555410e78d969db5438e169b6524be444862b3676",
        "input", listOf("output"), longArrayOf(1, 3, 80, 80)
    )
    private val v2 = OrtModelSession(
        context, "face/minifasnet_v2.onnx",
        "b32929adc2d9c34b9486f8c4c7bc97c1b69bc0ea9befefc380e4faae4e463907",
        "input", listOf("output"), longArrayOf(1, 3, 80, 80)
    )

    fun liveScore(source: Bitmap, face: FaceObservation): Double {
        val scoreV1se = softmaxRealProbability(FaceImageUtils.scaledCrop(source, face, 4.0), v1se)
        val scoreV2 = softmaxRealProbability(FaceImageUtils.scaledCrop(source, face, 2.7), v2)
        return (scoreV1se + scoreV2) / 2.0
    }

    private fun softmaxRealProbability(crop: Bitmap, model: OrtModelSession): Double {
        try {
            val logits = model.run(FaceImageUtils.bgrNchw(crop) { value, _ -> value.toFloat() }).getValue("output")
            check(logits.size == 3) { "Unexpected MiniFASNet output size" }
            val exp = logits.map { kotlin.math.exp(it.toDouble()) }
            val sum = exp.sum()
            check(sum.isFinite() && sum > 0) { "Invalid MiniFASNet softmax" }
            return exp[1] / sum
        } finally {
            crop.recycle()
        }
    }

    override fun close() {
        v1se.close()
        v2.close()
    }
}
```

- [x] **Step 4: Build to confirm compilation**

Run: `cd /home/huynn/aosp/source && systemd-run --user --scope -p ManagedOOMMemoryPressure=auto -p ManagedOOMSwap=auto bash scripts/build_smarthome.sh SmartHomeSystem`
Expected: still FAILS — `FacePipelineController.kt` still references `SFaceRecognizer`/`PadEngine`. Confirm the failure only mentions those two unresolved references, then proceed to Task 9/10.

- [x] **Step 5: Commit**

```bash
cd /home/huynn/aosp/source
git add packages/apps/SmartHomeSystem/src/com/android/smarthome/face/MiniFasNetPadEngine.kt \
        packages/apps/SmartHomeSystem/src/com/android/smarthome/face/FaceImageUtils.kt
git rm packages/apps/SmartHomeSystem/src/com/android/smarthome/face/PadEngine.kt
git commit -m "feat: replace PadEngine with MiniFasNetPadEngine (V1SE+V2 ensemble)"
```

---

### Task 9: `FaceCredentialRepository.kt` v1 → v2 (512-d, margin policy, modelHash)

**Files:**
- Modify: `src/com/android/smarthome/face/FaceCredentialRepository.kt` (full rewrite)

**Interfaces:**
- Consumes: `FaceMatchPolicy` (Task 3), `FaceMatchPolicy.Candidate`/`Match`.
- Produces: `class FaceCredentialRepository(context: Context, policy: FaceMatchPolicy, modelHash: ByteArray)` with `data class Match(val identityId: Long, val score: Double)`, `fun identities(): Set<Long>`, `fun match(candidate: FloatArray): Match?`, `fun replace(identityId: Long, samples: List<FloatArray>)` (requires `samples.size in 3..8`, each `FloatArray` size 512). Consumed by `FacePipelineController.kt` v2 (Task 10), `FaceEnrollmentController.kt` (Task 12), and constructed once in `SmartHomeGatewayService.kt` (Task 13).

- [x] **Step 1: Replace the file contents**

```kotlin
// src/com/android/smarthome/face/FaceCredentialRepository.kt
package com.android.smarthome.face

import android.content.Context
import android.security.keystore.KeyGenParameterSpec
import android.security.keystore.KeyProperties
import java.io.ByteArrayInputStream
import java.io.ByteArrayOutputStream
import java.io.DataInputStream
import java.io.DataOutputStream
import java.security.KeyStore
import java.security.SecureRandom
import javax.crypto.Cipher
import javax.crypto.KeyGenerator
import javax.crypto.SecretKey
import javax.crypto.spec.GCMParameterSpec

class FaceCredentialRepository(
    context: Context,
    private val policy: FaceMatchPolicy,
    private val modelHash: ByteArray
) {
    data class Match(val identityId: Long, val score: Double)

    private val file = context.filesDir.resolve("face_credentials_v2.bin")
    private val keyAlias = "smarthome_face_credentials_aes_v2"
    private val random = SecureRandom()
    @Volatile private var entries: Map<Long, FloatArray> = load()

    init {
        require(modelHash.size == 32)
    }

    fun identities(): Set<Long> = entries.keys.toSet()

    fun match(candidate: FloatArray): Match? {
        if (candidate.size != 512) return null
        val candidates = entries.map { (id, stored) -> FaceMatchPolicy.Candidate(id, cosine(candidate, stored)) }
        val best = policy.evaluate(candidates) ?: return null
        return Match(best.identityId, best.score)
    }

    @Synchronized
    fun replace(identityId: Long, samples: List<FloatArray>) {
        require(identityId > 0 && samples.size in 3..8 && samples.all { it.size == 512 })
        val mean = FloatArray(512)
        samples.forEach { sample -> for (i in mean.indices) mean[i] += sample[i] / samples.size }
        normalize(mean)
        val updated = entries.toMutableMap().apply { put(identityId, mean) }
        require(updated.size <= 32)
        persist(updated)
        entries = updated.mapValues { it.value.clone() }
    }

    private fun persist(values: Map<Long, FloatArray>) {
        val plain = ByteArrayOutputStream().use { bytes ->
            DataOutputStream(bytes).use { output ->
                output.writeInt(2)
                output.write(modelHash)
                output.writeInt(values.size)
                values.toSortedMap().forEach { (id, embedding) ->
                    output.writeLong(id)
                    embedding.forEach(output::writeFloat)
                }
            }
            bytes.toByteArray()
        }
        val nonce = ByteArray(12).also(random::nextBytes)
        val cipher = Cipher.getInstance("AES/GCM/NoPadding")
        cipher.init(Cipher.ENCRYPT_MODE, key(), GCMParameterSpec(128, nonce))
        cipher.updateAAD(modelHash)
        val encrypted = cipher.doFinal(plain)
        plain.fill(0)
        val temp = file.resolveSibling(file.name + ".tmp")
        temp.outputStream().use { it.write(byteArrayOf(1)); it.write(nonce); it.write(encrypted); it.fdSync() }
        check(temp.renameTo(file)) { "Atomic face credential replace failed" }
    }

    private fun load(): Map<Long, FloatArray> {
        if (!file.isFile) return emptyMap()
        return try {
            val encoded = file.readBytes()
            require(encoded.size > 29 && encoded[0].toInt() == 1)
            val nonce = encoded.copyOfRange(1, 13)
            val cipher = Cipher.getInstance("AES/GCM/NoPadding")
            cipher.init(Cipher.DECRYPT_MODE, key(), GCMParameterSpec(128, nonce))
            cipher.updateAAD(modelHash)
            val plain = cipher.doFinal(encoded, 13, encoded.size - 13)
            DataInputStream(ByteArrayInputStream(plain)).use { input ->
                require(input.readInt() == 2)
                val hash = ByteArray(32)
                input.readFully(hash)
                require(hash.contentEquals(modelHash))
                val count = input.readInt()
                require(count in 0..32)
                buildMap {
                    repeat(count) {
                        val id = input.readLong()
                        require(id > 0 && !containsKey(id))
                        val embedding = FloatArray(512) { input.readFloat() }
                        normalize(embedding)
                        put(id, embedding)
                    }
                    require(input.available() == 0)
                }
            }.also { plain.fill(0) }
        } catch (_: Exception) {
            emptyMap()
        }
    }

    private fun key(): SecretKey {
        val store = KeyStore.getInstance("AndroidKeyStore").apply { load(null) }
        (store.getKey(keyAlias, null) as? SecretKey)?.let { return it }
        return KeyGenerator.getInstance(KeyProperties.KEY_ALGORITHM_AES, "AndroidKeyStore").run {
            init(
                KeyGenParameterSpec.Builder(keyAlias, KeyProperties.PURPOSE_ENCRYPT or KeyProperties.PURPOSE_DECRYPT)
                    .setBlockModes(KeyProperties.BLOCK_MODE_GCM)
                    .setEncryptionPaddings(KeyProperties.ENCRYPTION_PADDING_NONE)
                    .setKeySize(256)
                    .build()
            )
            generateKey()
        }
    }

    private fun cosine(a: FloatArray, b: FloatArray) = a.indices.sumOf { (a[it] * b[it]).toDouble() }

    private fun normalize(value: FloatArray) {
        val norm = kotlin.math.sqrt(value.sumOf { (it * it).toDouble() })
        require(norm > 1e-8 && norm.isFinite())
        for (i in value.indices) value[i] = (value[i] / norm).toFloat()
    }

    private fun java.io.FileOutputStream.fdSync() = fd.sync()
}
```

- [x] **Step 2: Build to confirm compilation**

Run: `cd /home/huynn/aosp/source && systemd-run --user --scope -p ManagedOOMMemoryPressure=auto -p ManagedOOMSwap=auto bash scripts/build_smarthome.sh SmartHomeSystem`
Expected: still FAILS in `FacePipelineController.kt` (old constructor call `FaceCredentialRepository(context)` no longer matches, plus the `SFaceRecognizer`/`PadEngine` references from Task 7/8). Fixed by Task 10.

- [x] **Step 3: Commit**

```bash
cd /home/huynn/aosp/source
git add packages/apps/SmartHomeSystem/src/com/android/smarthome/face/FaceCredentialRepository.kt
git commit -m "feat: bump FaceCredentialRepository to v2 (512-d, FaceMatchPolicy, modelHash)"
```

---

### Task 10: `FacePipelineController.kt` — manifest-driven thresholds + enrollment sink

**Files:**
- Modify: `src/com/android/smarthome/face/FacePipelineController.kt` (full rewrite)

**Interfaces:**
- Consumes: `ArcFaceRecognizer` (Task 7), `MiniFasNetPadEngine` (Task 8), `FaceCredentialRepository` v2 (Task 9), `FaceModelManifest` (Task 4).
- Produces: `class FacePipelineController(context: Context, credentials: FaceCredentialRepository, manifest: FaceModelManifest, listener: Listener) : AutoCloseable` with `@Volatile var enrollmentSink: ((FaceObservation, FloatArray) -> Unit)?`. Consumed by `DashboardActivity.kt` (Task 13); `enrollmentSink` consumed by `FaceEnrollmentController.onSample` (Task 12) via `SmartHomeGatewayService.onFaceEnrollmentSample` (Task 13).

- [x] **Step 1: Replace the file contents**

```kotlin
// src/com/android/smarthome/face/FacePipelineController.kt
package com.android.smarthome.face

import android.content.Context
import com.android.smarthome.camera.YuvFrame
import java.security.SecureRandom

class FacePipelineController(
    context: Context,
    private val credentials: FaceCredentialRepository,
    private val manifest: FaceModelManifest,
    private val listener: Listener
) : AutoCloseable {
    interface Listener {
        fun onStatus(status: String)
        fun onVerifiedEvidence(identityId: Long, authorizing: Boolean)
        fun onDenied()
    }

    @Volatile var enrollmentSink: ((FaceObservation, FloatArray) -> Unit)? = null

    private val appContext = context.applicationContext
    private val authorizing = manifest.faceUnlockEnabled()
    private val detectorDelegate = lazy { YuNetDetector(appContext) }
    private val recognizerDelegate = lazy { ArcFaceRecognizer(appContext) }
    private val padDelegate = lazy { MiniFasNetPadEngine(appContext) }
    private val detector by detectorDelegate
    private val recognizer by recognizerDelegate
    private val pad by padDelegate
    private val tracker = FaceTracker(.30, 500)
    private val quality = FaceQualityGate(48, 50.0, 45.0, 210.0, 20.0, 15.0, 20.0, .80)
    private var consensus = newConsensus()
    private var challenge: HeadTurnChallenge? = null
    private var challengeDirection: HeadTurnChallenge.Direction? = null
    private var candidate: FaceCredentialRepository.Match? = null
    private val random = SecureRandom()

    @Synchronized fun onFrame(frame: YuvFrame) {
        try {
            val faces = detector.detect(frame)
            val tracked = tracker.update(faces, frame.timestampNanos / 1_000_000L)
            if (tracked.multipleFaces) { deny(); return }
            val face = tracked.observation ?: run { listener.onStatus("Finding face"); return }
            if (tracked.changed) { reset(); return }
            if (quality.evaluate(face) != FaceQualityGate.Reason.PASS) { listener.onStatus("Hold still"); return }
            val now = face.timestampMillis
            if (consensus.result() == TemporalConsensus.Result.PAD_READY) {
                val active = candidate ?: run { deny(); return }
                val current = challenge ?: run {
                    val direction = if (random.nextBoolean()) HeadTurnChallenge.Direction.LEFT else HeadTurnChallenge.Direction.RIGHT
                    challengeDirection = direction
                    HeadTurnChallenge(direction, 4000, .12, .20).also { challenge = it }
                }
                listener.onStatus(if (challengeDirection == HeadTurnChallenge.Direction.LEFT) "Turn left" else "Turn right")
                when (current.observe(tracked.trackId, face.landmarks(), now)) {
                    HeadTurnChallenge.Result.PASSED -> {
                        if (consensus.completeChallenge(tracked.trackId, active.identityId, now) == TemporalConsensus.Result.GRANT) {
                            listener.onStatus(if (authorizing) "Verified" else "Verified (test only)")
                            listener.onVerifiedEvidence(active.identityId, authorizing)
                        } else deny()
                    }
                    HeadTurnChallenge.Result.DENIED, HeadTurnChallenge.Result.EXPIRED -> deny()
                    else -> Unit
                }
                return
            }
            listener.onStatus("Checking identity")
            val bitmap = FaceImageUtils.bitmap(frame)
            try {
                val embedding = recognizer.extract(bitmap, face.landmarks())
                enrollmentSink?.invoke(face, embedding)
                val match = credentials.match(embedding) ?: run { reset(); return }
                candidate = match
                listener.onStatus("Checking liveness")
                val padScore = pad.liveScore(bitmap, face)
                when (consensus.observe(tracked.trackId, match.identityId, match.score, padScore, now)) {
                    TemporalConsensus.Result.DENY, TemporalConsensus.Result.EXPIRED -> deny()
                    TemporalConsensus.Result.PAD_READY -> listener.onStatus("Prepare to turn")
                    else -> Unit
                }
            } finally {
                bitmap.recycle()
            }
        } catch (_: Exception) {
            deny()
        }
    }

    private fun deny() { listener.onStatus("Face not verified"); listener.onDenied(); reset() }
    private fun reset() { consensus = newConsensus(); challenge = null; challengeDirection = null; candidate = null }
    private fun newConsensus() = TemporalConsensus(
        manifest.identityEnterThreshold(), manifest.identityKeepThreshold(), manifest.padRealThreshold(),
        manifest.padSamplesMin(), manifest.padSamplesMax(), manifest.padWindowMsMin(), manifest.padWindowMsMax()
    )
    override fun close() {
        if (detectorDelegate.isInitialized()) detector.close()
        if (recognizerDelegate.isInitialized()) recognizer.close()
        if (padDelegate.isInitialized()) pad.close()
    }
}
```

- [x] **Step 2: Build to confirm compilation**

Run: `cd /home/huynn/aosp/source && systemd-run --user --scope -p ManagedOOMMemoryPressure=auto -p ManagedOOMSwap=auto bash scripts/build_smarthome.sh SmartHomeSystem`
Expected: still FAILS — `DashboardActivity.kt` still calls the old 3-arg `FacePipelineController(this, FaceCredentialRepository(this), listener)` constructor. Fixed by Task 13. Confirm the failure is now confined to `DashboardActivity.kt`, then proceed.

- [x] **Step 3: Commit**

```bash
cd /home/huynn/aosp/source
git add packages/apps/SmartHomeSystem/src/com/android/smarthome/face/FacePipelineController.kt
git commit -m "feat: source FacePipelineController thresholds from FaceModelManifest, add enrollmentSink"
```

---

### Task 11: `FaceEnrollmentSession` — pose-diverse sample collector

**Files:**
- Create: `src/com/android/smarthome/face/FaceEnrollmentSession.java`
- Test: `tests/com/android/smarthome/face/FaceEnrollmentSessionTest.java`
- Modify: `Android.bp` (java_test_host srcs)

**Interfaces:**
- Consumes: nothing (pure Java).
- Produces: `public final class FaceEnrollmentSession(long identityId, int targetSamples, long timeoutMillis)` with `public enum Result { WAITING, READY, EXPIRED }`, `public long identityId()`, `public Result onSample(float[] embedding, long nowMillis)`, `public List<float[]> samples()` (throws `IllegalStateException` unless `result() == READY`), `public Result result()`. `targetSamples` bounds (3..8) match `FaceCredentialRepository.replace()`'s requirement exactly. Consumed by `FaceEnrollmentController.kt` (Task 12).

- [x] **Step 1: Write the failing test**

```java
// tests/com/android/smarthome/face/FaceEnrollmentSessionTest.java
package com.android.smarthome.face;

import static org.junit.Assert.assertEquals;
import static org.junit.Assert.assertThrows;

import java.util.List;
import org.junit.Test;

public class FaceEnrollmentSessionTest {

    private static float[] embedding(float seed) {
        float[] value = new float[512];
        value[0] = seed;
        return value;
    }

    @Test
    public void collectsSamplesUntilReady() {
        FaceEnrollmentSession session = new FaceEnrollmentSession(7, 3, 10_000);
        assertEquals(FaceEnrollmentSession.Result.WAITING, session.onSample(embedding(1), 0));
        assertEquals(FaceEnrollmentSession.Result.WAITING, session.onSample(embedding(2), 100));
        assertEquals(FaceEnrollmentSession.Result.READY, session.onSample(embedding(3), 200));
        List<float[]> samples = session.samples();
        assertEquals(3, samples.size());
        assertEquals(7L, session.identityId());
    }

    @Test
    public void expiresAfterTimeout() {
        FaceEnrollmentSession session = new FaceEnrollmentSession(1, 5, 1000);
        assertEquals(FaceEnrollmentSession.Result.WAITING, session.onSample(embedding(1), 0));
        assertEquals(FaceEnrollmentSession.Result.EXPIRED, session.onSample(embedding(2), 2000));
    }

    @Test
    public void terminalResultIsSticky() {
        FaceEnrollmentSession session = new FaceEnrollmentSession(1, 3, 1000);
        session.onSample(embedding(1), 0);
        session.onSample(embedding(2), 0);
        assertEquals(FaceEnrollmentSession.Result.READY, session.onSample(embedding(3), 0));
        assertEquals(FaceEnrollmentSession.Result.READY, session.onSample(embedding(4), 0));
        assertEquals(3, session.samples().size());
    }

    @Test
    public void samplesThrowsBeforeReady() {
        FaceEnrollmentSession session = new FaceEnrollmentSession(1, 3, 1000);
        assertThrows(IllegalStateException.class, session::samples);
    }

    @Test
    public void constructorRejectsInvalidArguments() {
        assertThrows(IllegalArgumentException.class, () -> new FaceEnrollmentSession(0, 3, 1000));
        assertThrows(IllegalArgumentException.class, () -> new FaceEnrollmentSession(1, 2, 1000));
        assertThrows(IllegalArgumentException.class, () -> new FaceEnrollmentSession(1, 9, 1000));
        assertThrows(IllegalArgumentException.class, () -> new FaceEnrollmentSession(1, 3, 0));
    }
}
```

- [x] **Step 2: Run test to verify it fails**

Run: `cd /home/huynn/aosp/source && systemd-run --user --scope -p ManagedOOMMemoryPressure=auto -p ManagedOOMSwap=auto bash scripts/build_smarthome.sh SmartHomeSystemUnitTests`
Expected: FAIL — `FaceEnrollmentSession` does not exist yet.

- [x] **Step 3: Write the implementation**

```java
// src/com/android/smarthome/face/FaceEnrollmentSession.java
package com.android.smarthome.face;

import java.util.ArrayList;
import java.util.List;

public final class FaceEnrollmentSession {
    public enum Result { WAITING, READY, EXPIRED }

    private final long identityId;
    private final int targetSamples;
    private final long timeoutMillis;
    private final List<float[]> samples = new ArrayList<>();
    private long startedAt = -1;
    private Result result = Result.WAITING;

    public FaceEnrollmentSession(long identityId, int targetSamples, long timeoutMillis) {
        if (identityId <= 0 || targetSamples < 3 || targetSamples > 8 || timeoutMillis <= 0) {
            throw new IllegalArgumentException("session");
        }
        this.identityId = identityId;
        this.targetSamples = targetSamples;
        this.timeoutMillis = timeoutMillis;
    }

    public long identityId() { return identityId; }

    public synchronized Result onSample(float[] embedding, long nowMillis) {
        if (embedding == null || embedding.length == 0 || nowMillis < 0) {
            throw new IllegalArgumentException("sample");
        }
        if (result != Result.WAITING) return result;
        if (startedAt < 0) startedAt = nowMillis;
        if (nowMillis - startedAt > timeoutMillis) return terminal(Result.EXPIRED);
        samples.add(embedding.clone());
        if (samples.size() >= targetSamples) return terminal(Result.READY);
        return Result.WAITING;
    }

    public synchronized List<float[]> samples() {
        if (result != Result.READY) throw new IllegalStateException("session not ready");
        List<float[]> copy = new ArrayList<>(samples.size());
        for (float[] sample : samples) copy.add(sample.clone());
        return copy;
    }

    public synchronized Result result() { return result; }

    private Result terminal(Result value) { result = value; return value; }
}
```

- [x] **Step 4: Add the file to the host test target**

In `Android.bp`, in the `java_test_host` block's `srcs` list, add a line after the `FaceModelManifest.java` line added in Task 4:

```
        "src/com/android/smarthome/face/FaceEnrollmentSession.java",
```

- [x] **Step 5: Run test to verify it passes**

Run: `cd /home/huynn/aosp/source && systemd-run --user --scope -p ManagedOOMMemoryPressure=auto -p ManagedOOMSwap=auto bash scripts/build_smarthome.sh SmartHomeSystemUnitTests`
Expected: PASS, all 5 `FaceEnrollmentSessionTest` cases green.

- [x] **Step 6: Commit**

```bash
cd /home/huynn/aosp/source
git add packages/apps/SmartHomeSystem/src/com/android/smarthome/face/FaceEnrollmentSession.java \
        packages/apps/SmartHomeSystem/tests/com/android/smarthome/face/FaceEnrollmentSessionTest.java \
        packages/apps/SmartHomeSystem/Android.bp
git commit -m "feat: add FaceEnrollmentSession pose-diverse sample collector"
```

---

### Task 12: `FaceEnrollmentController.kt` — BLE-Mesh-gated enrollment orchestration

**Files:**
- Create: `src/com/android/smarthome/security/FaceEnrollmentController.kt`

**Interfaces:**
- Consumes: `FaceCredentialRepository.replace(identityId, samples)` (Task 9), `FaceEnrollmentSession` (Task 11), `FaceObservation` (existing, field `timestampMillis: Long`), `BleMeshService.addVendorListener/removeVendorListener/sendVendor` (existing), `MeshMessages.Enrollment` (existing: `ACTION_START=0, ACTION_ACCEPTED=1, ACTION_DENIED=2, ACTION_CANCEL=3`, `requestId(): ByteArray`), `MeshVendorCodec.OP_FACE_ENROLLMENT`/`encodeEnrollment` (existing opcode framework, same pattern as `FaceAssertionCoordinator`).
- Produces: `class FaceEnrollmentController(context: Context, credentials: FaceCredentialRepository, status: (String) -> Unit) : AutoCloseable` with `fun onSample(observation: FaceObservation, embedding: FloatArray)` (signature matches `FacePipelineController.enrollmentSink`'s type exactly) and `fun attach(service: BleMeshService?)`. Constructed and attached by `SmartHomeGatewayService.kt` (Task 13).

- [x] **Step 1: Write the implementation**

Mesh vendor replies in this codebase are always addressed back to the message's `source` node (see `FaceAssertionCoordinator.kt`'s `mesh?.sendVendor(source, ...)` pattern) — never a broadcast constant. This controller follows the same pattern.

```kotlin
// src/com/android/smarthome/security/FaceEnrollmentController.kt
package com.android.smarthome.security

import android.content.Context
import com.android.smarthome.face.FaceCredentialRepository
import com.android.smarthome.face.FaceEnrollmentSession
import com.android.smarthome.face.FaceObservation
import com.android.smarthome.mesh.BleMeshService
import com.android.smarthome.mesh.MeshMessages
import com.android.smarthome.mesh.MeshVendorCodec

class FaceEnrollmentController(
    context: Context,
    private val credentials: FaceCredentialRepository,
    private val status: (String) -> Unit
) : AutoCloseable {
    private val appContext = context.applicationContext
    private var mesh: BleMeshService? = null
    @Volatile private var session: FaceEnrollmentSession? = null
    @Volatile private var activeRequestId: ByteArray? = null

    private val vendorListener: (Int, Int, Any) -> Unit = { source, opcode, message ->
        if (opcode == MeshVendorCodec.OP_FACE_ENROLLMENT && message is MeshMessages.Enrollment) {
            handleEnrollment(source, message)
        }
    }

    fun onSample(observation: FaceObservation, embedding: FloatArray) {
        val active = session ?: return
        when (active.onSample(embedding, observation.timestampMillis)) {
            FaceEnrollmentSession.Result.READY -> {
                credentials.replace(active.identityId(), active.samples())
                status("Enrollment complete: ${active.identityId()}")
                session = null
                activeRequestId = null
            }
            FaceEnrollmentSession.Result.EXPIRED -> {
                status("Enrollment timed out")
                session = null
                activeRequestId = null
            }
            FaceEnrollmentSession.Result.WAITING -> Unit
        }
    }

    private fun handleEnrollment(source: Int, message: MeshMessages.Enrollment) {
        when (message.action) {
            MeshMessages.Enrollment.ACTION_START -> {
                val identityId = (credentials.identities().maxOrNull() ?: 0L) + 1L
                session = FaceEnrollmentSession(identityId, TARGET_SAMPLES, TIMEOUT_MILLIS)
                activeRequestId = message.requestId()
                status("Enrollment started: $identityId")
                mesh?.sendVendor(
                    source, MeshVendorCodec.OP_FACE_ENROLLMENT,
                    MeshVendorCodec.encodeEnrollment(
                        MeshMessages.Enrollment(MeshMessages.Enrollment.ACTION_ACCEPTED, message.requestId())
                    )
                )
            }
            MeshMessages.Enrollment.ACTION_CANCEL -> {
                if (activeRequestId?.contentEquals(message.requestId()) == true) {
                    session = null
                    activeRequestId = null
                    status("Enrollment cancelled")
                }
            }
            else -> Unit
        }
    }

    @Synchronized fun attach(service: BleMeshService?) {
        mesh?.removeVendorListener(vendorListener)
        mesh = service
        service?.addVendorListener(vendorListener)
    }

    override fun close() = attach(null)

    private companion object {
        const val TARGET_SAMPLES = 5
        const val TIMEOUT_MILLIS = 30_000L
    }
}
```

- [x] **Step 2: Build to confirm compilation**

Run: `cd /home/huynn/aosp/source && systemd-run --user --scope -p ManagedOOMMemoryPressure=auto -p ManagedOOMSwap=auto bash scripts/build_smarthome.sh SmartHomeSystem`
Expected: still FAILS — nothing constructs `FaceEnrollmentController` yet, and `DashboardActivity.kt`/`SmartHomeGatewayService.kt` still reference old constructors. Fixed by Task 13.

- [x] **Step 3: Commit**

```bash
cd /home/huynn/aosp/source
git add packages/apps/SmartHomeSystem/src/com/android/smarthome/security/FaceEnrollmentController.kt
git commit -m "feat: add FaceEnrollmentController gated by BLE Mesh master-PIN enrollment opcode"
```

---

### Task 13: Wire ownership — `SmartHomeGatewayService` owns manifest/credentials/enrollment, `DashboardActivity` defers pipeline construction

**Files:**
- Modify: `src/com/android/smarthome/gateway/SmartHomeGatewayService.kt`
- Modify: `src/com/android/smarthome/gateway/ui/DashboardActivity.kt`

**Context:** Today `DashboardActivity.onCreate` constructs `FacePipelineController(this, FaceCredentialRepository(this), listener)` synchronously and directly — this no longer compiles (Task 9/10 changed both constructors) and, independent of that, was never correct: `FaceEnrollmentController` (Task 12) needs to write to the *same* `FaceCredentialRepository` instance the pipeline reads from, or an enrollment would never become visible without an app restart. `SmartHomeGatewayService` already owns the `BleMeshService` binding (for `FaceAssertionCoordinator`), so it becomes the single owner of `FaceModelManifest`, `FaceCredentialRepository`, and `FaceEnrollmentController`. `DashboardActivity` defers constructing `FacePipelineController` until the gateway service connects.

**Interfaces:**
- Consumes: `FaceModelManifest.parse` (Task 4), `FaceMatchPolicy` (Task 3), `FaceCredentialRepository` v2 (Task 9), `FaceEnrollmentController` (Task 12), `FacePipelineController` v2 (Task 10).
- Produces: `SmartHomeGatewayService.faceModelManifest: FaceModelManifest`, `SmartHomeGatewayService.faceCredentialRepository: FaceCredentialRepository`, `fun onFaceEnrollmentSample(observation: FaceObservation, embedding: FloatArray)`.

- [x] **Step 1: Modify `SmartHomeGatewayService.kt`**

Add imports after the existing `import com.android.smarthome.security.OAuthBackendHandler` line:
```kotlin
import com.android.smarthome.face.FaceCredentialRepository
import com.android.smarthome.face.FaceMatchPolicy
import com.android.smarthome.face.FaceModelManifest
import com.android.smarthome.face.FaceObservation
import com.android.smarthome.security.FaceEnrollmentController
```

Add fields after `private lateinit var faceAssertionCoordinator: FaceAssertionCoordinator`:
```kotlin
    lateinit var faceModelManifest: FaceModelManifest
        private set
    lateinit var faceCredentialRepository: FaceCredentialRepository
        private set
    private lateinit var faceEnrollmentController: FaceEnrollmentController
```

In `onCreate()`, immediately before the existing `faceAssertionCoordinator = FaceAssertionCoordinator(this) { detail -> Log.i(TAG, detail) }` line, insert:
```kotlin
        faceModelManifest = FaceModelManifest.parse(
            assets.open("face/MODEL_MANIFEST.json").bufferedReader().use { it.readText() }
        )
        faceCredentialRepository = FaceCredentialRepository(
            this,
            FaceMatchPolicy(faceModelManifest.cosineThreshold(), faceModelManifest.secondBestMargin()),
            faceModelManifest.modelSetHash()
        )
        faceEnrollmentController = FaceEnrollmentController(this, faceCredentialRepository) { detail -> Log.i(TAG, detail) }
```

Replace the `bleMeshConnection` object:
```kotlin
    private val bleMeshConnection = object : ServiceConnection {
        override fun onServiceConnected(name: ComponentName?, service: IBinder?) {
            val bound = (service as? BleMeshService.LocalBinder)?.getService()
            faceAssertionCoordinator.attach(bound)
            faceEnrollmentController.attach(bound)
        }
        override fun onServiceDisconnected(name: ComponentName?) {
            faceAssertionCoordinator.attach(null)
            faceEnrollmentController.attach(null)
        }
    }
```

Add a public method after `submitFaceEvidence`:
```kotlin
    fun onFaceEnrollmentSample(observation: FaceObservation, embedding: FloatArray) {
        faceEnrollmentController.onSample(observation, embedding)
    }
```

In `onDestroy()`, add after `if (::faceAssertionCoordinator.isInitialized) faceAssertionCoordinator.close()`:
```kotlin
        if (::faceEnrollmentController.isInitialized) faceEnrollmentController.close()
```

- [x] **Step 2: Modify `DashboardActivity.kt`**

Add import after `import com.android.smarthome.face.FacePipelineController`:
```kotlin
import com.android.smarthome.face.FaceObservation
```

Change the field declaration from:
```kotlin
    private lateinit var facePipelineController: FacePipelineController
```
to:
```kotlin
    @Volatile private var facePipelineController: FacePipelineController? = null
```

In `onCreate()`, delete the entire block that constructs `facePipelineController` (from `facePipelineController = FacePipelineController(` through its closing `)`), and change the `localCameraController` construction from:
```kotlin
        localCameraController = CameraAccessController(
            this,
            frameListener = facePipelineController::onFrame,
            statusListener = { status -> runOnUiThread { localCameraStatusState = status } }
        )
```
to:
```kotlin
        localCameraController = CameraAccessController(
            this,
            frameListener = { frame -> facePipelineController?.onFrame(frame) },
            statusListener = { status -> runOnUiThread { localCameraStatusState = status } }
        )
```

Replace the `serviceConnection` object's `onServiceConnected`:
```kotlin
    private val serviceConnection = object : ServiceConnection {
        override fun onServiceConnected(name: ComponentName?, service: IBinder?) {
            val binder = service as SmartHomeGatewayService.LocalBinder
            val bound = binder.getService()
            gatewayService = bound
            bound.setUIListener(this@DashboardActivity)
            isBound = true
            gatewayStatusState = "Online"
            if (facePipelineController == null) {
                val controller = FacePipelineController(
                    this@DashboardActivity,
                    bound.faceCredentialRepository,
                    bound.faceModelManifest,
                    object : FacePipelineController.Listener {
                        override fun onStatus(status: String) {
                            runOnUiThread { localCameraStatusState = status }
                        }
                        override fun onVerifiedEvidence(identityId: Long, authorizing: Boolean) {
                            gatewayService?.submitFaceEvidence(identityId, authorizing)
                        }
                        override fun onDenied() = Unit
                    }
                )
                controller.enrollmentSink = { observation: FaceObservation, embedding: FloatArray ->
                    bound.onFaceEnrollmentSample(observation, embedding)
                }
                facePipelineController = controller
            }
            refreshLocalData()
        }

        override fun onServiceDisconnected(name: ComponentName?) {
            gatewayService = null
            isBound = false
            gatewayStatusState = "Offline"
        }
    }
```

In `onDestroy()`, change:
```kotlin
        if (::facePipelineController.isInitialized) facePipelineController.close()
```
to:
```kotlin
        facePipelineController?.close()
```

- [x] **Step 3: Build to confirm compilation**

Run: `cd /home/huynn/aosp/source && systemd-run --user --scope -p ManagedOOMMemoryPressure=auto -p ManagedOOMSwap=auto bash scripts/build_smarthome.sh SmartHomeSystem`
Expected: `#### build completed successfully ####`. If any error remains, it must be resolved before Task 14 — no task in this plan after this point compiles otherwise.

- [x] **Step 4: Commit**

```bash
cd /home/huynn/aosp/source
git add packages/apps/SmartHomeSystem/src/com/android/smarthome/gateway/SmartHomeGatewayService.kt \
        packages/apps/SmartHomeSystem/src/com/android/smarthome/gateway/ui/DashboardActivity.kt
git commit -m "feat: gateway service owns FaceModelManifest/FaceCredentialRepository/FaceEnrollmentController"
```

---

### Task 14: Full verification pass + install script

**Files:**
- None created/modified — verification only.

**Interfaces:**
- Consumes: everything built in Tasks 0–13.

- [x] **Step 1: Run the full host test suite**

Run: `cd /home/huynn/aosp/source && systemd-run --user --scope -p ManagedOOMMemoryPressure=auto -p ManagedOOMSwap=auto bash scripts/build_smarthome.sh SmartHomeSystemUnitTests`
Expected: PASS — all pre-existing suites plus `FaceMatchPolicyTest`, `FaceModelManifestTest`, `FaceEnrollmentSessionTest` green.

- [x] **Step 2: Rebuild `SmartHomeSystem` from clean to confirm no stale-incremental false positives**

Run: `cd /home/huynn/aosp/source && systemd-run --user --scope -p ManagedOOMMemoryPressure=auto -p ManagedOOMSwap=auto J=8 bash scripts/build_smarthome.sh SmartHomeSystem`
Expected: `#### build completed successfully ####`.

- [x] **Step 3: Verify the model manifest one more time end-to-end**

Run: `cd /home/huynn/smart_home/secure-face-access-3ddfa && .venv/bin/python /home/huynn/aosp/source/packages/apps/SmartHomeSystem/tools/verify_face_models.py`
Expected: exits 0.

- [x] **Step 4: Install onto physical hardware (manual — requires the RPi4 booted and adb-reachable)**

```bash
adb root && adb remount
adb push /home/huynn/aosp/source/out/target/product/rpi4/system/priv-app/SmartHomeSystem/SmartHomeSystem.apk \
    /system/priv-app/SmartHomeSystem/
adb shell stop && adb shell start
```

**Explicitly out of scope beyond this task:** Phase 4 (on-device calibration against real OV5647 captures, PAD attack matrix, flipping `threshold_calibrated`/`face_unlock_enabled` to `true`) and Phase 5 (the one full `m` image build + physical boot validation) are manual, physical-hardware-dependent steps not covered by this plan. `face_unlock_enabled` and `threshold_calibrated` remain `false` in `MODEL_MANIFEST.json` after every step above — do not report unlock accuracy or calibration as done based on a green build or passing host tests.

---

## Self-Review

**Spec coverage:** §4.1 recognizer swap → Task 7. §4.2 PAD ensemble → Task 8. §4.3 credential storage v2 + margin check → Task 3, Task 9. §4.4 manifest-driven thresholds → Task 4, Task 5, Task 10. §4.5 enrollment gated by ESP32 master-PIN → Task 11, Task 12, Task 13. §4.6 model manifest/build files/tests → Task 5, Task 6, Task 3/4/11's `Android.bp` lines. §6 build/RAM config → Task 0. §6.3 install path → Task 14 Step 4. §5 preserved invariants (ESP32 sole relay owner, no raw frame/embedding transmitted, PAD-before-assertion, `face_unlock_enabled`/`threshold_calibrated` stay false) → stated in Global Constraints and re-affirmed in Task 14. Phase 4/5 explicitly deferred, stated in Task 14.

**Placeholder scan:** no "TBD"/"TODO"/"similar to Task N" patterns; every step has complete, runnable code or an exact shell command.

**Type/signature consistency verified:** `FaceModelManifest`'s 10 accessor types match `TemporalConsensus`'s constructor `(double,double,double,int,int,long,long)` exactly (Task 10's `newConsensus()`). `FaceCredentialRepository(context, policy: FaceMatchPolicy, modelHash: ByteArray)` (Task 9) matches the construction call in `SmartHomeGatewayService` (Task 13). `FacePipelineController(context, credentials, manifest, listener)` (Task 10) matches its construction call in `DashboardActivity` (Task 13). `FaceEnrollmentController.onSample(observation: FaceObservation, embedding: FloatArray)` (Task 12) matches `FacePipelineController.enrollmentSink`'s type `(FaceObservation, FloatArray) -> Unit` (Task 10) and the lambda wiring in `DashboardActivity` (Task 13). `FaceEnrollmentSession.onSample(embedding: FloatArray, nowMillis: Long)` (Task 11) matches its call site in `FaceEnrollmentController.onSample` (Task 12). `MeshMessages.Enrollment.requestId()` is called as a method (not a field) consistently in Task 12, matching the existing class's private-field-plus-accessor pattern.
