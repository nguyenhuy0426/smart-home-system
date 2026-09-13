# Room RTSP Camera Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Add one shared, admin-configurable RTSP camera per room, with validate-before-save, inline/full-screen LibVLC playback, Wi-Fi autoplay, cellular confirmation, and liquid-glass UI consistent with the existing Android app.

**Architecture:** Store camera records under `homes/{homeId}/roomCameras/{roomId}` and parse them into the existing home snapshot. Keep RTSP URL validation, Firebase persistence, network policy, LibVLC playback, and Fragment rendering behind separate focused classes; the room screen coordinates them without owning protocol details. Firebase Rules remain the authoritative admin-write boundary, while the client repeats the role check for immediate feedback.

**Tech Stack:** Java 11, Android Views/XML, Material 3, Firebase Authentication/Realtime Database, LibVLC Android `3.7.5`, JUnit 4, Mocha, Firebase Realtime Database Emulator.

## Global Constraints

- Keep `minSdk 24`, `targetSdk 36`, Java 11, XML layouts, and ViewBinding settings unchanged.
- Use `org.videolan.android:libvlc-all:3.7.5`; do not use a `4.0.0-eap` build.
- Accept only `rtsp://` URLs, with a maximum length of 2048 characters.
- Store at most one camera at `homes/{homeId}/roomCameras/{roomId}`.
- Only `device_admin` may create, replace, or remove camera configuration; all authenticated home members may read it.
- A replacement becomes authoritative only after usable video output and a successful Firebase write.
- Wi-Fi autoplays; cellular requires a user action, including after a Wi-Fi-to-cellular transition.
- Never place a raw RTSP URL in logs, errors, analytics, notification text, `Bundle`, or saved-instance state.
- Preserve `android:usesCleartextTraffic="false"`; LibVLC uses its own RTSP transport and this feature must not weaken the app-wide network policy.
- Reuse the current `sh_*` palette, typography, spacing rhythm, rounded shapes, translucent dark surfaces, soft light borders, and liquid-glass treatment.
- Do not modify, stage, or commit the unrelated working-tree changes under `node_rfid_finger_print`.
- The Firebase rules file is outside the mobile-app writable root; obtain the required workspace approval before changing `SmartHomeSystem/config/firebase_database.rules.example.json`, root `firebase.json`, root `package.json`, or root rule tests.

---

## File structure

### New Android production files

- `app/src/main/java/com/example/smart_home_mobile_app/data/RoomCameraConfig.java` — immutable room camera record.
- `app/src/main/java/com/example/smart_home_mobile_app/data/RtspUrlValidator.java` — pure Java URL validation with secret-safe failures.
- `app/src/main/java/com/example/smart_home_mobile_app/repository/RoomCameraRepository.java` — Firebase save/delete operations.
- `app/src/main/java/com/example/smart_home_mobile_app/camera/CameraNetworkType.java` — normalized network state.
- `app/src/main/java/com/example/smart_home_mobile_app/camera/CameraPlaybackState.java` — UI-facing playback state.
- `app/src/main/java/com/example/smart_home_mobile_app/camera/CameraPlaybackPolicy.java` — pure autoplay/cellular decision logic.
- `app/src/main/java/com/example/smart_home_mobile_app/camera/RoomCameraAccess.java` — pure admin-role predicate.
- `app/src/main/java/com/example/smart_home_mobile_app/camera/ConnectivityMonitor.java` — Android connectivity callback adapter.
- `app/src/main/java/com/example/smart_home_mobile_app/camera/RtspPlaybackEngine.java` — player seam used by the coordinator and tests.
- `app/src/main/java/com/example/smart_home_mobile_app/camera/LibVlcRtspPlaybackEngine.java` — LibVLC `3.7.5` adapter.
- `app/src/main/java/com/example/smart_home_mobile_app/camera/RtspPlayerController.java` — one-session lifecycle/state coordinator.
- `app/src/main/java/com/example/smart_home_mobile_app/camera/RtspStreamValidator.java` — 12-second validate-before-save session.
- `app/src/main/java/com/example/smart_home_mobile_app/ui/screens/CameraSettingsDialogFragment.java` — liquid-glass configuration dialog.
- `app/src/main/java/com/example/smart_home_mobile_app/ui/screens/CameraFullscreenDialogFragment.java` — full-screen surface hosted by the room Fragment.
- `app/src/main/res/layout/dialog_camera_settings.xml` — settings form and hidden validation video surface.
- `app/src/main/res/layout/dialog_camera_fullscreen.xml` — full-screen camera UI.
- `app/src/main/res/drawable/bg_camera_glass.xml` — translucent camera overlay/card background.
- `app/src/main/res/drawable/bg_camera_glass_input.xml` — liquid-glass text input surface if Material box styling alone is insufficient.
- `app/src/main/res/drawable/ic_fullscreen.xml` — full-screen affordance.
- `app/src/main/res/drawable/ic_chevron_right.xml` — settings-row chevron.
- `app/src/main/res/drawable/ic_visibility.xml` and `ic_visibility_off.xml` — credential visibility affordance when the Material end-icon mode does not supply theme-correct icons.

### New Android tests

- `app/src/test/java/com/example/smart_home_mobile_app/data/RtspUrlValidatorTest.java`
- `app/src/test/java/com/example/smart_home_mobile_app/camera/CameraPlaybackPolicyTest.java`
- `app/src/test/java/com/example/smart_home_mobile_app/camera/RoomCameraAccessTest.java`
- `app/src/test/java/com/example/smart_home_mobile_app/camera/RtspPlayerControllerTest.java`

### Modified Android files

- `gradle/libs.versions.toml`
- `app/build.gradle`
- `app/src/main/java/com/example/smart_home_mobile_app/data/HomeSnapshot.java`
- `app/src/main/java/com/example/smart_home_mobile_app/data/HomeSnapshotParser.java`
- `app/src/main/java/com/example/smart_home_mobile_app/data/FakeData.java`
- `app/src/main/java/com/example/smart_home_mobile_app/firebase/RealtimeGateway.java`
- `app/src/main/java/com/example/smart_home_mobile_app/firebase/FirebaseRealtimeGateway.java`
- `app/src/main/java/com/example/smart_home_mobile_app/repository/RoomRepository.java`
- `app/src/main/java/com/example/smart_home_mobile_app/ui/SmartHomeAppController.java`
- `app/src/main/java/com/example/smart_home_mobile_app/ui/screens/RoomDetailFragment.java`
- `app/src/main/res/layout/fragment_room_detail.xml`
- `app/src/main/res/values/colors.xml`
- `app/src/main/res/values/styles.xml`
- `app/src/main/res/values/strings.xml`
- `app/src/test/java/com/example/smart_home_mobile_app/data/HomeSnapshotParserTest.java`
- `app/src/test/java/com/example/smart_home_mobile_app/repository/RepositoryTest.java`

### Firebase root files

- `SmartHomeSystem/config/firebase_database.rules.example.json`
- `firebase.json`
- `package.json`
- `test/database_rules.test.js`

---

### Task 1: Camera model, URL validation, and snapshot parsing

**Files:**
- Create: `smart_home_mobile_app/app/src/main/java/com/example/smart_home_mobile_app/data/RoomCameraConfig.java`
- Create: `smart_home_mobile_app/app/src/main/java/com/example/smart_home_mobile_app/data/RtspUrlValidator.java`
- Modify: `smart_home_mobile_app/app/src/main/java/com/example/smart_home_mobile_app/data/HomeSnapshot.java`
- Modify: `smart_home_mobile_app/app/src/main/java/com/example/smart_home_mobile_app/data/HomeSnapshotParser.java`
- Modify: `smart_home_mobile_app/app/src/main/java/com/example/smart_home_mobile_app/data/FakeData.java`
- Test: `smart_home_mobile_app/app/src/test/java/com/example/smart_home_mobile_app/data/RtspUrlValidatorTest.java`
- Test: `smart_home_mobile_app/app/src/test/java/com/example/smart_home_mobile_app/data/HomeSnapshotParserTest.java`

**Interfaces:**
- Produces: `RoomCameraConfig(String roomId, String rtspUrl, String updatedBy, long updatedAtEpochMs)`.
- Produces: `RtspUrlValidator.validate(String): String`, returning the trimmed URL or throwing a fixed, secret-free `IllegalArgumentException`.
- Produces: `HomeSnapshot.roomCameras: Map<String, RoomCameraConfig>` and `cameraForRoom(String)`.

- [ ] **Step 1: Write failing URL validation tests**

```java
@Test public void acceptsAnonymousAndCredentialRtspUrls() {
    assertEquals("rtsp://203.0.113.8:8554/live",
            RtspUrlValidator.validate("  rtsp://203.0.113.8:8554/live  "));
    assertEquals("rtsp://admin:secret@example.test:554/Streaming/Channels/101",
            RtspUrlValidator.validate(
                    "rtsp://admin:secret@example.test:554/Streaming/Channels/101"));
}

@Test public void rejectsNonRtspMalformedAndOverlongUrlsWithoutEchoingSecret() {
    assertRejected("http://admin:secret@example.test/live");
    assertRejected("rtsp://");
    assertRejected("rtsp://host/" + repeat('x', 2048));
}

private static void assertRejected(String raw) {
    try {
        RtspUrlValidator.validate(raw);
        fail("Expected invalid RTSP URL");
    } catch (IllegalArgumentException error) {
        assertEquals("Link RTSP không hợp lệ", error.getMessage());
        assertFalse(error.getMessage().contains("secret"));
    }
}
```

- [ ] **Step 2: Run the focused validator test and confirm the missing-class failure**

Run from `smart_home_mobile_app`:

```bash
./gradlew testDebugUnitTest --tests '*.RtspUrlValidatorTest'
```

Expected: FAIL because `RtspUrlValidator` does not exist.

- [ ] **Step 3: Implement the immutable model and pure validator**

Use `java.net.URI`; require a nonblank host, exact lowercase/uppercase-insensitive scheme `rtsp`, and `raw.length() <= 2048`. Catch `URISyntaxException` and throw only `new IllegalArgumentException("Link RTSP không hợp lệ")`. Do not include the raw URL in the model's `toString()`; either omit `toString()` or return only `RoomCameraConfig{roomId=...}`.

```java
public final class RoomCameraConfig {
    public final String roomId;
    public final String rtspUrl;
    public final String updatedBy;
    public final long updatedAtEpochMs;

    public RoomCameraConfig(String roomId, String rtspUrl,
                            String updatedBy, long updatedAtEpochMs) {
        this.roomId = roomId;
        this.rtspUrl = rtspUrl;
        this.updatedBy = updatedBy;
        this.updatedAtEpochMs = updatedAtEpochMs;
    }
}
```

- [ ] **Step 4: Add a failing parser test for exact room association and malformed-record rejection**

Add to `HomeSnapshotParserTest`:

```java
@Test public void parsesOneCameraPerExactRoomAndSkipsMalformedRecords() {
    HomeSnapshot snapshot = HomeSnapshotParser.parse("home_1", "user_1", map(
            "members", map("user_1", map("role", "home_member")),
            "rooms", map("living", "Phòng khách", "bedroom", "Phòng ngủ"),
            "roomCameras", map(
                    "living", map("rtspUrl", "rtsp://cam.example/live",
                            "updatedBy", "admin_1", "updatedAtEpochMs", 42L),
                    "bedroom", map("rtspUrl", "http://wrong.example/live",
                            "updatedBy", "admin_1", "updatedAtEpochMs", 43L))));

    assertEquals(1, snapshot.roomCameras.size());
    assertEquals("rtsp://cam.example/live", snapshot.cameraForRoom("living").rtspUrl);
    assertNull(snapshot.cameraForRoom("bedroom"));
}
```

- [ ] **Step 5: Extend `HomeSnapshot` and `HomeSnapshotParser` minimally**

Add an unmodifiable, insertion-ordered `Map<String, RoomCameraConfig>` to the primary constructor and keep the existing six-argument constructor as a compatibility overload that delegates with `Collections.emptyMap()`. Add:

```java
public RoomCameraConfig cameraForRoom(String roomId) {
    return roomId == null ? null : roomCameras.get(roomId);
}
```

In `HomeSnapshotParser.parse`, call `parseRoomCameras(root.get("roomCameras"))`. The parser must accept only identifier-shaped room keys, map values, valid RTSP URLs, a nonblank `updatedBy`, and numeric timestamps. It skips malformed records without logging their URL.

- [ ] **Step 6: Update `FakeData` and run focused tests**

Give `FakeData.SAMPLE_HOME_SNAPSHOT` an empty camera map through the compatibility constructor; do not add a fake playable stream. Run:

```bash
./gradlew testDebugUnitTest --tests '*.RtspUrlValidatorTest' --tests '*.HomeSnapshotParserTest'
```

Expected: PASS.

- [ ] **Step 7: Commit the data slice**

```bash
git add smart_home_mobile_app/app/src/main/java/com/example/smart_home_mobile_app/data \
  smart_home_mobile_app/app/src/test/java/com/example/smart_home_mobile_app/data
git commit -m "feat: parse room camera configuration"
```

---

### Task 2: Firebase persistence, atomic room cleanup, and security rules

**Files:**
- Create: `smart_home_mobile_app/app/src/main/java/com/example/smart_home_mobile_app/repository/RoomCameraRepository.java`
- Modify: `smart_home_mobile_app/app/src/main/java/com/example/smart_home_mobile_app/firebase/RealtimeGateway.java`
- Modify: `smart_home_mobile_app/app/src/main/java/com/example/smart_home_mobile_app/firebase/FirebaseRealtimeGateway.java`
- Modify: `smart_home_mobile_app/app/src/main/java/com/example/smart_home_mobile_app/repository/RoomRepository.java`
- Modify: `smart_home_mobile_app/app/src/test/java/com/example/smart_home_mobile_app/repository/RepositoryTest.java`
- Modify: `SmartHomeSystem/config/firebase_database.rules.example.json`
- Modify: `firebase.json`
- Modify: `package.json`
- Create: `test/database_rules.test.js`

**Interfaces:**
- Consumes: `RtspUrlValidator.validate(String)`.
- Produces: `RealtimeGateway.update(Map<String, Object>, WriteCallback)` for atomic root-relative updates.
- Produces: `RoomCameraRepository.save(homeId, roomId, uid, rtspUrl, Callback)` and `delete(homeId, roomId, Callback)`.

- [ ] **Step 1: Add failing repository tests**

Extend `RepositoryTest.FakeGateway` to capture an `updatedValues` map, then add:

```java
@Test public void cameraSaveUsesRoomPathAndServerTimestampWithoutLeakingUrlInCallback() {
    FakeGateway gateway = new FakeGateway(null, null);
    RoomCameraRepository repository = new RoomCameraRepository(gateway);
    RealtimeError[] result = new RealtimeError[1];
    repository.save("home_1", "living", "admin_1",
            "rtsp://user:secret@cam.example/live", error -> result[0] = error);

    assertNull(result[0]);
    assertEquals("homes/home_1/roomCameras/living", gateway.writtenPath);
    assertEquals("admin_1", gateway.writtenValue.get("updatedBy"));
    assertEquals("rtsp://user:secret@cam.example/live",
            gateway.writtenValue.get("rtspUrl"));
    assertNotNull(gateway.writtenValue.get("updatedAtEpochMs"));
}

@Test public void deletingRoomAtomicallyDeletesItsCamera() {
    FakeGateway gateway = new FakeGateway(null, null);
    new RoomRepository(gateway, () -> "unused")
            .delete("home_1", "living", (id, error) -> assertNull(error));
    assertTrue(gateway.updatedValues.containsKey("homes/home_1/rooms/living"));
    assertTrue(gateway.updatedValues.containsKey("homes/home_1/roomCameras/living"));
    assertNull(gateway.updatedValues.get("homes/home_1/rooms/living"));
    assertNull(gateway.updatedValues.get("homes/home_1/roomCameras/living"));
}
```

- [ ] **Step 2: Run the repository test and confirm it fails**

```bash
./gradlew testDebugUnitTest --tests '*.RepositoryTest'
```

Expected: FAIL because the repository and atomic update seam do not exist.

- [ ] **Step 3: Add the atomic update gateway and camera repository**

Add to `RealtimeGateway`:

```java
void update(Map<String, Object> pathValues, WriteCallback callback);
```

In `FirebaseRealtimeGateway.update`, validate every root-relative path with the same segment policy used by `reference(path)`, then call `database.getReference().updateChildren(pathValues)`. Map Firebase exceptions through the existing permission/offline error conversion path.

`RoomCameraRepository.save` writes exactly these keys:

```java
Map<String, Object> payload = new LinkedHashMap<>();
payload.put("rtspUrl", RtspUrlValidator.validate(rtspUrl));
payload.put("updatedBy", requireUid(uid));
payload.put("updatedAtEpochMs", ServerValue.TIMESTAMP);
gateway.write("homes/" + homeId + "/roomCameras/" + roomId,
        payload, callback::onResult);
```

`delete` writes `null` to the exact camera path. Both methods validate `homeId` and `roomId` using the repository identifier convention and throw fixed messages that never contain the URL.

- [ ] **Step 4: Change `RoomRepository.delete` to one multi-location update**

```java
Map<String, Object> updates = new LinkedHashMap<>();
updates.put("homes/" + homeId + "/rooms/" + roomId, null);
updates.put("homes/" + homeId + "/roomCameras/" + roomId, null);
gateway.update(updates,
        error -> callback.onResult(error == null ? roomId : null, error));
```

Update every test fake implementing `RealtimeGateway` with the new method.

- [ ] **Step 5: Add failing Firebase Rules emulator tests**

Create `test/database_rules.test.js` with fixtures for `admin_1` (`device_admin`) and `member_1` (`home_member`). Cover:

```javascript
it("allows members to read and only device admins to write a room camera", async () => {
  await assertSucceeds(get(ref(memberDb, "homes/home_1/roomCameras/living")));
  await assertFails(set(ref(memberDb, "homes/home_1/roomCameras/living"), validCamera));
  await assertSucceeds(set(ref(adminDb, "homes/home_1/roomCameras/living"), validCamera));
});

it("rejects non-rtsp, mismatched uid, overlong, and nonexistent-room records", async () => {
  await assertFails(set(cameraRef(adminDb, "living"), {...validCamera, rtspUrl: "http://bad"}));
  await assertFails(set(cameraRef(adminDb, "living"), {...validCamera, updatedBy: "member_1"}));
  await assertFails(set(cameraRef(adminDb, "missing"), validCamera));
});

it("allows a device admin to delete a room and its camera atomically", async () => {
  await assertSucceeds(update(ref(adminDb), {
    "homes/home_1/rooms/living": null,
    "homes/home_1/roomCameras/living": null
  }));
});
```

Use `initializeTestEnvironment`, `assertSucceeds`, `assertFails`, and `withSecurityRulesDisabled` from `@firebase/rules-unit-testing`; load the rules file from `SmartHomeSystem/config/firebase_database.rules.example.json`.

- [ ] **Step 6: Implement the exact Firebase Rules boundary**

Under `homes/$homeId`, add explicit `rooms/$roomId` admin writes for the existing RoomRepository, and add `roomCameras/$roomId`:

```json
"rooms": {
  "$roomId": {
    ".write": "auth != null && root.child('homes').child($homeId).child('members').child(auth.uid).child('role').val() === 'device_admin'",
    ".validate": "!newData.exists() || (newData.isString() && newData.val().length > 0 && newData.val().length <= 100) || (newData.hasChildren(['label']) && newData.child('label').isString() && newData.child('label').val().length > 0 && newData.child('label').val().length <= 100)"
  }
},
"roomCameras": {
  "$roomId": {
    ".write": "auth != null && root.child('homes').child($homeId).child('members').child(auth.uid).child('role').val() === 'device_admin'",
    ".validate": "!newData.exists() || (root.child('homes').child($homeId).child('rooms').child($roomId).exists() && newData.hasChildren(['rtspUrl', 'updatedBy', 'updatedAtEpochMs']))",
    "rtspUrl": {
      ".validate": "newData.isString() && newData.val().length <= 2048 && newData.val().matches(/^rtsp:\\/\\/.+/)"
    },
    "updatedBy": { ".validate": "newData.val() === auth.uid" },
    "updatedAtEpochMs": { ".validate": "newData.isNumber() && newData.val() > 0" },
    "$other": { ".validate": false }
  }
}
```

Configure the Realtime Database emulator on port `9000` in `firebase.json`. Add:

```json
"test:database-rules": "firebase emulators:exec --project demo-smart-home --only database \"mocha test/database_rules.test.js\""
```

to root `package.json` scripts without changing dependencies.

- [ ] **Step 7: Run persistence and rules tests**

From `smart_home_mobile_app`:

```bash
./gradlew testDebugUnitTest --tests '*.RepositoryTest'
```

From the repository root:

```bash
npm run test:database-rules
```

Expected: both commands PASS. If the emulator binary is unavailable, request network approval to download the official emulator rather than weakening or skipping the rules tests.

- [ ] **Step 8: Commit persistence and rules together**

```bash
git add smart_home_mobile_app/app/src/main/java/com/example/smart_home_mobile_app/firebase \
  smart_home_mobile_app/app/src/main/java/com/example/smart_home_mobile_app/repository \
  smart_home_mobile_app/app/src/test/java/com/example/smart_home_mobile_app/repository \
  SmartHomeSystem/config/firebase_database.rules.example.json firebase.json package.json \
  test/database_rules.test.js
git commit -m "feat: persist room camera configuration securely"
```

---

### Task 3: Controller authorization and camera actions

**Files:**
- Modify: `smart_home_mobile_app/app/src/main/java/com/example/smart_home_mobile_app/ui/SmartHomeAppController.java`
- Create: `smart_home_mobile_app/app/src/main/java/com/example/smart_home_mobile_app/camera/RoomCameraAccess.java`
- Test: `smart_home_mobile_app/app/src/test/java/com/example/smart_home_mobile_app/camera/RoomCameraAccessTest.java`

**Interfaces:**
- Consumes: `RoomCameraRepository.save/delete` and `HomeSnapshot.cameraForRoom`.
- Produces: `SmartHomeAppController.saveRoomCamera(String roomId, String rtspUrl, CameraActionCallback)`.
- Produces: `SmartHomeAppController.removeRoomCamera(String roomId, CameraActionCallback)`.
- Produces: `SmartHomeAppController.canConfigureRoomCamera(): boolean`.

- [ ] **Step 1: Write failing role-policy tests**

```java
@Test public void onlyDeviceAdminCanConfigureCamera() {
    assertTrue(RoomCameraAccess.canConfigure("device_admin"));
    assertFalse(RoomCameraAccess.canConfigure("home_member"));
    assertFalse(RoomCameraAccess.canConfigure("access_admin"));
    assertFalse(RoomCameraAccess.canConfigure("gateway_service"));
    assertFalse(RoomCameraAccess.canConfigure(null));
}
```

- [ ] **Step 2: Run the test and confirm it fails**

```bash
./gradlew testDebugUnitTest --tests '*.RoomCameraAccessTest'
```

Expected: FAIL because `RoomCameraAccess` does not exist.

- [ ] **Step 3: Implement the role predicate and controller wiring**

`RoomCameraAccess.canConfigure` returns only `"device_admin".equals(role)`.

Initialize `RoomCameraRepository` beside `RoomRepository` from the same `RealtimeGateway`. Add:

```java
public interface CameraActionCallback {
    void onResult(String errorMessage);
}

public boolean canConfigureRoomCamera() {
    return !previewMode && homeState.snapshot != null
            && RoomCameraAccess.canConfigure(homeState.snapshot.home.role);
}
```

Both save and remove methods must verify authentication, selected home, loaded snapshot, exact room existence, role, and repository availability. They call the callback with `null` on success or a Vietnamese, secret-free error on failure. They must never put `rtspUrl` into `commandMessage`.

- [ ] **Step 4: Compile and run all unit tests**

```bash
./gradlew testDebugUnitTest
```

Expected: PASS.

- [ ] **Step 5: Commit controller authorization**

```bash
git add smart_home_mobile_app/app/src/main/java/com/example/smart_home_mobile_app/ui/SmartHomeAppController.java \
  smart_home_mobile_app/app/src/main/java/com/example/smart_home_mobile_app/camera/RoomCameraAccess.java \
  smart_home_mobile_app/app/src/test/java/com/example/smart_home_mobile_app/camera/RoomCameraAccessTest.java
git commit -m "feat: authorize room camera actions"
```

---

### Task 4: Network policy and single-session playback coordinator

**Files:**
- Modify: `smart_home_mobile_app/gradle/libs.versions.toml`
- Modify: `smart_home_mobile_app/app/build.gradle`
- Create: `smart_home_mobile_app/app/src/main/java/com/example/smart_home_mobile_app/camera/CameraNetworkType.java`
- Create: `smart_home_mobile_app/app/src/main/java/com/example/smart_home_mobile_app/camera/CameraPlaybackState.java`
- Create: `smart_home_mobile_app/app/src/main/java/com/example/smart_home_mobile_app/camera/CameraPlaybackPolicy.java`
- Create: `smart_home_mobile_app/app/src/main/java/com/example/smart_home_mobile_app/camera/RtspPlaybackEngine.java`
- Create: `smart_home_mobile_app/app/src/main/java/com/example/smart_home_mobile_app/camera/RtspPlayerController.java`
- Test: `smart_home_mobile_app/app/src/test/java/com/example/smart_home_mobile_app/camera/CameraPlaybackPolicyTest.java`
- Test: `smart_home_mobile_app/app/src/test/java/com/example/smart_home_mobile_app/camera/RtspPlayerControllerTest.java`

**Interfaces:**
- Produces: normalized network values `OFFLINE`, `WIFI`, `CELLULAR`, `OTHER`.
- Produces: playback states `IDLE`, `WAITING_FOR_CELLULAR_CONFIRMATION`, `CONNECTING`, `PLAYING`, `ERROR`, `RELEASED`.
- Produces: `RtspPlayerController` methods `show(config, network)`, `onNetworkChanged(network)`, `confirmCellularPlayback()`, `retry()`, `attach(VLCVideoLayout)`, `detach()`, and `release()`.

- [ ] **Step 1: Add and resolve the stable LibVLC dependency**

Add to `libs.versions.toml`:

```toml
[versions]
libvlc = "3.7.5"

[libraries]
libvlc = { module = "org.videolan.android:libvlc-all", version.ref = "libvlc" }
```

Add `implementation libs.libvlc` to `app/build.gradle`. Run:

```bash
./gradlew :app:dependencies --configuration debugRuntimeClasspath
```

Expected: dependency output contains `org.videolan.android:libvlc-all:3.7.5`. If download is blocked, request network approval; do not substitute an unreviewed artifact.

- [ ] **Step 2: Write failing pure network-policy tests**

```java
@Test public void wifiAutoplaysCellularWaitsAndOfflineStops() {
    assertEquals(AUTOPLAY, CameraPlaybackPolicy.decide(WIFI, false));
    assertEquals(REQUIRE_CONFIRMATION, CameraPlaybackPolicy.decide(CELLULAR, false));
    assertEquals(PLAY, CameraPlaybackPolicy.decide(CELLULAR, true));
    assertEquals(STOP_OFFLINE, CameraPlaybackPolicy.decide(OFFLINE, true));
}
```

- [ ] **Step 3: Write failing coordinator tests with a fake engine**

Cover these exact transitions:

```java
controller.show(config, WIFI);       // engine.play once, state CONNECTING
engine.emitVideoOutput();            // state PLAYING
controller.onNetworkChanged(CELLULAR); // engine.stop, state WAITING...
controller.confirmCellularPlayback();  // engine.play second time
controller.release();                // engine.release once, state RELEASED
```

Also verify `retry()` is manual after `ERROR`, `show(null, WIFI)` stays `IDLE`, and no transition message contains `config.rtspUrl`.

- [ ] **Step 4: Run the tests and confirm missing-type failures**

```bash
./gradlew testDebugUnitTest --tests '*.CameraPlaybackPolicyTest' --tests '*.RtspPlayerControllerTest'
```

- [ ] **Step 5: Implement the pure policy, engine seam, and coordinator**

Define the engine callback using app-owned failure categories rather than LibVLC constants:

```java
public interface RtspPlaybackEngine {
    interface Listener {
        void onVideoOutput();
        void onFailure(Failure failure);
        void onStopped();
    }

    enum Failure { CONNECTION, NO_VIDEO, UNSUPPORTED, UNKNOWN }

    void setListener(Listener listener);
    void attach(VLCVideoLayout layout);
    void detach();
    void play(String rtspUrl);
    void stop();
    void release();
}
```

The coordinator stores the URL privately, exposes only a fixed localized message per failure, and allows exactly one engine. `release()` is idempotent. A Wi-Fi-to-cellular transition clears cellular approval before stopping.

- [ ] **Step 6: Run the focused tests and then all unit tests**

```bash
./gradlew testDebugUnitTest --tests '*.CameraPlaybackPolicyTest' --tests '*.RtspPlayerControllerTest'
./gradlew testDebugUnitTest
```

Expected: PASS.

- [ ] **Step 7: Commit the policy/coordinator slice**

```bash
git add smart_home_mobile_app/gradle/libs.versions.toml smart_home_mobile_app/app/build.gradle \
  smart_home_mobile_app/app/src/main/java/com/example/smart_home_mobile_app/camera \
  smart_home_mobile_app/app/src/test/java/com/example/smart_home_mobile_app/camera
git commit -m "feat: coordinate room camera playback policy"
```

---

### Task 5: LibVLC engine, validation session, and connectivity adapter

**Files:**
- Create: `smart_home_mobile_app/app/src/main/java/com/example/smart_home_mobile_app/camera/ConnectivityMonitor.java`
- Create: `smart_home_mobile_app/app/src/main/java/com/example/smart_home_mobile_app/camera/LibVlcRtspPlaybackEngine.java`
- Create: `smart_home_mobile_app/app/src/main/java/com/example/smart_home_mobile_app/camera/RtspStreamValidator.java`

**Interfaces:**
- Consumes: `RtspPlaybackEngine` and its fixed failure categories.
- Produces: real LibVLC playback and `RtspStreamValidator.validate(url, surface, callback)`.

- [ ] **Step 1: Implement `ConnectivityMonitor` against API 24**

Use `ConnectivityManager.registerDefaultNetworkCallback`. Map a validated network with `TRANSPORT_WIFI` to `WIFI`, `TRANSPORT_CELLULAR` to `CELLULAR`, another validated transport to `OTHER`, and absent/unvalidated capability to `OFFLINE`. Provide idempotent `start(Listener)` and `stop()` and deliver callbacks on the main thread.

- [ ] **Step 2: Implement the LibVLC adapter using only documented 3.x APIs**

Core construction and playback:

```java
libVlc = new LibVLC(appContext, Collections.singletonList("--network-caching=300"));
mediaPlayer = new MediaPlayer(libVlc);
mediaPlayer.setEventListener(this::onPlayerEvent);

Media media = new Media(libVlc, Uri.parse(rtspUrl));
media.setHWDecoderEnabled(true, false);
media.addOption(":rtsp-tcp");
mediaPlayer.setMedia(media);
media.release();
mediaPlayer.play();
```

Give the adapter a `LibVlcRtspPlaybackEngine(Context, boolean muted)` constructor. The room player passes `false`; validation passes `true` and calls `mediaPlayer.setVolume(0)`. Map `MediaPlayer.Event.Vout` with `event.getVoutCount() > 0` to `onVideoOutput()`. Map `EncounteredError` to `UNKNOWN` unless LibVLC provides direct, reliable evidence for a narrower category. Attach and detach with the `VLCVideoLayout` APIs, release `MediaPlayer` before `LibVLC`, and make all cleanup idempotent. Do not enable LibVLC verbose logging and do not log the MRL.

- [ ] **Step 3: Implement 12-second validate-before-save**

`RtspStreamValidator` owns a separate `LibVlcRtspPlaybackEngine` and main-thread `Handler`. It validates into a real, attached 1dp `VLCVideoLayout` supplied by the dialog. It succeeds only on `onVideoOutput`, returns a fixed failure message on player error, returns `Camera không trả về hình ảnh` at 12 seconds, and releases on every terminal path or `cancel()`.

Expose:

```java
public interface Callback {
    void onResult(boolean playable, String errorMessage);
}

public void validate(String rtspUrl, VLCVideoLayout surface, Callback callback);
public void cancel();
```

- [ ] **Step 4: Compile the real integration**

```bash
./gradlew compileDebugJavaWithJavac testDebugUnitTest
```

Expected: PASS; this catches LibVLC API drift before UI work.

- [ ] **Step 5: Commit the integration slice**

```bash
git add smart_home_mobile_app/app/src/main/java/com/example/smart_home_mobile_app/camera
git commit -m "feat: add LibVLC RTSP playback engine"
```

---

### Task 6: Liquid-glass camera settings dialog

**Files:**
- Create: `smart_home_mobile_app/app/src/main/java/com/example/smart_home_mobile_app/ui/screens/CameraSettingsDialogFragment.java`
- Create: `smart_home_mobile_app/app/src/main/res/layout/dialog_camera_settings.xml`
- Create: `smart_home_mobile_app/app/src/main/res/drawable/bg_camera_glass.xml`
- Create: `smart_home_mobile_app/app/src/main/res/drawable/bg_camera_glass_input.xml`
- Create: `smart_home_mobile_app/app/src/main/res/drawable/ic_visibility.xml`
- Create: `smart_home_mobile_app/app/src/main/res/drawable/ic_visibility_off.xml`
- Modify: `smart_home_mobile_app/app/src/main/res/values/colors.xml`
- Modify: `smart_home_mobile_app/app/src/main/res/values/styles.xml`
- Modify: `smart_home_mobile_app/app/src/main/res/values/strings.xml`

**Interfaces:**
- Consumes: `RtspUrlValidator` and a `VLCVideoLayout` validation surface.
- Produces: dialog `Host` callbacks for current URL, validate-and-save, and remove.

- [ ] **Step 1: Define the dialog contract without putting secrets in arguments**

```java
public interface Host {
    String currentCameraUrl(String roomId);
    void validateAndSaveCamera(String roomId, String rtspUrl,
                               VLCVideoLayout validationSurface, ResultCallback callback);
    void removeCamera(String roomId, ResultCallback callback);
}

public static CameraSettingsDialogFragment newInstance(String roomId, String roomName) {
    // Bundle contains only roomId and roomName, never rtspUrl.
}
```

Resolve the host from the parent Fragment so rotation/recreation does not depend on a setter-held callback.

- [ ] **Step 2: Build the liquid-glass layout**

Use a rounded translucent container derived from `bg_onboarding_glass.xml`: warm dark translucency, 1dp low-alpha light stroke, 24–28dp corners, and no bright opaque sheet background. Use `TextInputLayout` with a password-toggle end icon, `inputType="textUri|textPassword"`, one `TextInputEditText`, a small error label, progress indicator, hidden 1dp `VLCVideoLayout`, and `Hủy` / `Kiểm tra và lưu` actions. The delete action is visible only when a camera exists.

Required text resources:

```xml
<string name="camera_settings_title">Cài đặt camera — %1$s</string>
<string name="camera_rtsp_hint">Link RTSP</string>
<string name="camera_validate_save">Kiểm tra và lưu</string>
<string name="camera_validating">Đang kiểm tra kết nối…</string>
<string name="camera_remove">Xóa camera</string>
```

- [ ] **Step 3: Implement dialog state and secret-safe behavior**

On open, request the current URL from `Host` and place it directly into the password-obscured field. On submit, call `RtspUrlValidator.validate`; show only its fixed message on failure. During validation disable input/actions and show progress. On success dismiss. On failure re-enable editing and show the supplied fixed message. Cancel validation in `onDestroyView`.

Require confirmation before removal; the confirmation copy contains the room name, not the URL. Dismiss only after Firebase removal succeeds.

- [ ] **Step 4: Compile resources and inspect the rendered XML**

```bash
./gradlew processDebugResources compileDebugJavaWithJavac
```

Expected: PASS. Use Android Studio Layout Preview or a debug device to confirm the glass border, text contrast, password toggle, keyboard resizing, and button spacing at a compact phone width.

- [ ] **Step 5: Commit the dialog slice**

```bash
git add smart_home_mobile_app/app/src/main/java/com/example/smart_home_mobile_app/ui/screens/CameraSettingsDialogFragment.java \
  smart_home_mobile_app/app/src/main/res/layout/dialog_camera_settings.xml \
  smart_home_mobile_app/app/src/main/res/drawable smart_home_mobile_app/app/src/main/res/values
git commit -m "feat: add liquid glass camera settings"
```

---

### Task 7: Room playback UI and full-screen transfer

**Files:**
- Modify: `smart_home_mobile_app/app/src/main/java/com/example/smart_home_mobile_app/ui/screens/RoomDetailFragment.java`
- Modify: `smart_home_mobile_app/app/src/main/res/layout/fragment_room_detail.xml`
- Create: `smart_home_mobile_app/app/src/main/java/com/example/smart_home_mobile_app/ui/screens/CameraFullscreenDialogFragment.java`
- Create: `smart_home_mobile_app/app/src/main/res/layout/dialog_camera_fullscreen.xml`
- Create: `smart_home_mobile_app/app/src/main/res/drawable/ic_fullscreen.xml`
- Create: `smart_home_mobile_app/app/src/main/res/drawable/ic_chevron_right.xml`
- Modify: `smart_home_mobile_app/app/src/main/res/values/strings.xml`

**Interfaces:**
- Consumes: snapshot camera data, admin role, connectivity monitor, validator, player controller, and settings-dialog host contract.
- Produces: all approved room camera UI states and one active player shared with full screen.

- [ ] **Step 1: Replace the placeholder internals with layered video/state views**

Keep the existing 230dp rounded camera card. Add one `VLCVideoLayout`, an overlay for empty/loading/error/cellular confirmation, progress indicator, primary action, live pill, camera title/status, and full-screen button. Add the `Cài đặt camera RTSP` liquid-glass row below the card with its chevron. Do not change the device-control section.

- [ ] **Step 2: Wire snapshot and role rendering**

In `render(HomeUiState)`:

```java
RoomCameraConfig camera = snapshot.cameraForRoom(roomId);
boolean canConfigure = "device_admin".equals(snapshot.home.role);
settingsRow.setVisibility(canConfigure ? View.VISIBLE : View.GONE);
cameraName.setText("Camera — " + roomName);
playerController.show(camera, connectivityMonitor.current());
```

Call `show` only when the camera identity/value actually changes or the view first becomes visible; ordinary Firebase state notifications must not restart a playing stream.

- [ ] **Step 3: Implement settings validation/save orchestration**

`RoomDetailFragment` implements `CameraSettingsDialogFragment.Host`. It creates one `RtspStreamValidator`, validates the candidate, then calls `controller.saveRoomCamera`. If Firebase write fails, return `Camera phát được nhưng chưa thể lưu cấu hình` and leave the old player/config untouched. `removeCamera` calls `controller.removeRoomCamera` and stops playback only after success.

- [ ] **Step 4: Bind network and lifecycle behavior**

Start the `ConnectivityMonitor` and attach the inline layout in `onStart`; stop monitoring, cancel validation, and release the player in `onStop`/`onDestroyView` according to actual Fragment visibility. Render controller states as:

```text
IDLE -> empty camera copy
WAITING_FOR_CELLULAR_CONFIRMATION -> “Phát camera”
CONNECTING -> progress + “Đang kết nối camera…”
PLAYING -> video + “TRỰC TIẾP” + full-screen button
ERROR -> fixed message + “Thử lại”
RELEASED -> no UI callback
```

Guard every asynchronous callback with the current view lifecycle and room ID.

- [ ] **Step 5: Add full-screen dialog and move the one video output**

Show `CameraFullscreenDialogFragment` through `getChildFragmentManager()`. The child finds a parent `Host` with:

```java
void attachFullscreenSurface(VLCVideoLayout layout);
void restoreInlineSurface();
CameraPlaybackState currentCameraPlaybackState();
void retryCamera();
```

On full-screen view creation, detach the inline layout and attach the full-screen layout to the same `RtspPlayerController`; on dismissal/destroy, restore the inline surface. Never create a second playback controller in the dialog. Let Activity recreation release the old player before a new Fragment instance reconnects, preventing simultaneous native players during rotation.

- [ ] **Step 6: Compile, run unit tests, and build the debug APK**

```bash
./gradlew testDebugUnitTest assembleDebug
```

Expected: PASS and `app/build/outputs/apk/debug/app-debug.apk` exists.

- [ ] **Step 7: Commit the complete room UI slice**

```bash
git add smart_home_mobile_app/app/src/main/java/com/example/smart_home_mobile_app/ui/screens \
  smart_home_mobile_app/app/src/main/res/layout/fragment_room_detail.xml \
  smart_home_mobile_app/app/src/main/res/layout/dialog_camera_fullscreen.xml \
  smart_home_mobile_app/app/src/main/res/drawable smart_home_mobile_app/app/src/main/res/values/strings.xml
git commit -m "feat: play RTSP cameras in room details"
```

---

### Task 8: Integrated verification and documentation

**Files:**
- Modify: `smart_home_mobile_app/FIREBASE_SETUP.md`
- Modify only if behavior/status text is now stale: `smart_home_mobile_app/PHASE5_STATUS.md`

**Interfaces:**
- Consumes: the complete feature.
- Produces: repeatable setup/deployment instructions and a verification record.

- [ ] **Step 1: Update Firebase and camera setup documentation**

Document the `roomCameras` schema, admin/member permissions, rules deployment command, NAT/TCP expectation, credential exposure trade-off, Wi-Fi/cellular policy, and the fact that the repository ESP32 JPEG/Bearer stream remains a separately validated compatibility case. Remove the old blanket statement that live preview is disabled; replace it with the precise direct-RTSP limitation.

- [ ] **Step 2: Run every automated check from clean task outputs**

From `smart_home_mobile_app`:

```bash
./gradlew testDebugUnitTest assembleDebug
```

From repository root:

```bash
npm run test:database-rules
```

Expected: both exit 0. Record any unavailable emulator/device check as unverified; do not describe it as passed.

- [ ] **Step 3: Inspect security and scope**

```bash
git diff --check
git diff --name-only fdafbb4..HEAD
rg -n "rtspUrl|rtsp://|secret@" smart_home_mobile_app/app/src/main/java
```

Expected: URL references occur only in the camera model/validation/player/persistence flow; there are no `Log.*` calls that concatenate URLs, no hard-coded deployable endpoint, and no unrelated RFID files in the diff.

- [ ] **Step 4: Execute the physical-device checklist**

On a signed debug APK and a real member/admin Firebase setup:

1. Admin adds an anonymous VLC-compatible ESP32-style URL on Wi-Fi; validation succeeds and video appears in only that room.
2. Admin adds an EZVIZ-style credential URL; UI masks credentials and logcat does not contain them.
3. Member sees and plays both configurations but cannot see configuration controls or write through a crafted client under emulator rules.
4. A bad replacement times out/fails and the previous Firebase record remains.
5. Wi-Fi autoplays; cellular waits; Wi-Fi-to-cellular stops and asks again.
6. Inline/full-screen/back/rotation do not create overlapping audio/video sessions.
7. Leaving the room stops network traffic and releases the player.
8. Delete camera and delete room both remove the correct `roomCameras/{roomId}` record.
9. Verify layout and keyboard behavior on the compact phone shown in the reference and on one modern device.

- [ ] **Step 5: Commit documentation only after evidence is recorded**

```bash
git add smart_home_mobile_app/FIREBASE_SETUP.md smart_home_mobile_app/PHASE5_STATUS.md
git commit -m "docs: document room RTSP camera setup"
```

- [ ] **Step 6: Request final code review before declaring completion**

Invoke `superpowers:requesting-code-review`, provide the design spec, this plan, the exact commit range from `fdafbb4`, automated command outputs, and the device checks that were or were not executed. Fix only validated in-scope findings, rerun affected checks, then invoke `superpowers:verification-before-completion` before the final handoff.
