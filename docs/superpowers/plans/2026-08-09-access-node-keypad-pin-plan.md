# Access Node Keypad and Local PIN Implementation Plan

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** Add shared I2C MPR121 input, secure local PIN administration, grouped fingerprint enrollment, and redacted BLE Mesh keypad events to `node_rfid_finger_print` without changing relay ownership.

**Architecture:** Pure C state machines decode touch masks, framed keypad input, administration, rate limits, and fingerprint grouping under host tests. ESP-IDF adapters own I2C, NVS, GPIO, OLED, TM1026M, and BLE Mesh. `access_ui_task` orchestrates queues; only the existing relay owner can write GPIO4.

**Tech Stack:** C11, ESP-IDF 5.3.x APIs, FreeRTOS task notifications/queues, ESP-IDF new I2C master driver, MPR121 at `0x5A`, PBKDF2-HMAC-SHA256 through mbedTLS, encrypted-capable NVS, ESP-BLE-MESH vendor model, CMake/CTest, PlatformIO.

## Global Constraints

- MPR121 uses 3.3 V, SDA GPIO8, SCL GPIO9, active-low IRQ GPIO6, and expected address `0x5A`.
- SSD1306 remains on the same bus at probed address `0x3C` or `0x3D`; exactly one component creates the I2C master bus.
- GPIO5 held for eight seconds bootstraps the first master PIN; GPIO5 plus GPIO0 held for 15 seconds at startup clears only PIN state.
- Master PIN length is 8–12 digits; door and one-use PIN length is 6–12 digits.
- PIN, individual keypad digits, raw RFID UID, raw fingerprint page ID, and secret key material never appear in logs or Mesh payloads.
- `*000#` through `*009#` implement the approved command table and every administrative action requires the master PIN.
- BLE Mesh is the offline transport. HTTP is not required for keypad wake or local access.
- TM1026M undocumented ACK values remain denied; physical enablement requires serial evidence.
- Only the existing relay owner writes GPIO4; new code emits credential or forced-OFF requests through existing queues.
- Host/build success is not physical peripheral or relay proof.

---

### Task 1: Pure keypad decoder and framed input state machine

**Files:**
- Create: `node_rfid_finger_print/include/keypad_input.h`
- Create: `node_rfid_finger_print/src/keypad_input.c`
- Create: `node_rfid_finger_print/test/test_keypad_pin.c`
- Modify: `node_rfid_finger_print/test/CMakeLists.txt`

**Interfaces:**
- Produces: `keypad_decode_touch(uint16_t current_mask, uint16_t previous_mask, char *out_key)` returning `KEYPAD_TOUCH_NONE`, `KEYPAD_TOUCH_KEY_DOWN`, `KEYPAD_TOUCH_RELEASE`, or `KEYPAD_TOUCH_INVALID`.
- Produces: `keypad_session_init(keypad_session_t *)` and `keypad_session_feed(keypad_session_t *, char key, int64_t now_ms, keypad_submission_t *)`.
- Produces: `keypad_session_tick(keypad_session_t *, int64_t now_ms)` to enforce the 15-second inter-key timeout.
- Consumes: a 12-entry `KEYPAD_ELECTRODE_MAP` verified later on hardware.

- [ ] **Step 1: Add failing decoder and parser tests**

```c
static void test_single_touch_requires_release(void)
{
    char key = '\0';
    assert(keypad_decode_touch(1U << 0, 0, &key) == KEYPAD_TOUCH_KEY_DOWN);
    assert(key == '1');
    assert(keypad_decode_touch(1U << 0, 1U << 0, &key) == KEYPAD_TOUCH_NONE);
    assert(keypad_decode_touch(0, 1U << 0, &key) == KEYPAD_TOUCH_RELEASE);
    assert(keypad_decode_touch((1U << 0) | (1U << 1), 0, &key) == KEYPAD_TOUCH_INVALID);
}

static void test_frame_submit_and_timeout(void)
{
    keypad_session_t session;
    keypad_submission_t submission;
    keypad_session_init(&session);
    assert(keypad_session_feed(&session, '*', 0, &submission) == KEYPAD_INPUT_STARTED);
    assert(keypad_session_feed(&session, '1', 10, &submission) == KEYPAD_INPUT_ACCEPTED);
    assert(keypad_session_feed(&session, '2', 20, &submission) == KEYPAD_INPUT_ACCEPTED);
    assert(keypad_session_feed(&session, '3', 30, &submission) == KEYPAD_INPUT_ACCEPTED);
    assert(keypad_session_feed(&session, '#', 40, &submission) == KEYPAD_INPUT_SUBMITTED);
    assert(strcmp(submission.digits, "123") == 0);
    keypad_session_feed(&session, '*', 100, &submission);
    keypad_session_feed(&session, '9', 110, &submission);
    assert(keypad_session_tick(&session, 15111) == KEYPAD_INPUT_TIMED_OUT);
    assert(session.length == 0U);
}
```

- [ ] **Step 2: Build the host suite and verify RED**

Run:

```bash
cmake -S node_rfid_finger_print/test -B /tmp/access-node-tests
cmake --build /tmp/access-node-tests --target keypad_pin_tests
```

Expected: compilation fails because `keypad_input.h` and its symbols do not exist.

- [ ] **Step 3: Implement bounded pure input logic**

```c
#define KEYPAD_MAX_DIGITS 12U
#define KEYPAD_INTER_KEY_TIMEOUT_MS 15000LL

static const char KEYPAD_ELECTRODE_MAP[12] = {
    '1', '2', '3', '4', '5', '6', '7', '8', '9', '*', '0', '#'
};

keypad_touch_result_t keypad_decode_touch(uint16_t current, uint16_t previous,
                                           char *out_key)
{
    current &= 0x0FFFU;
    previous &= 0x0FFFU;
    if (current == 0U && previous != 0U) return KEYPAD_TOUCH_RELEASE;
    if (current == previous) return KEYPAD_TOUCH_NONE;
    if (current == 0U || (current & (current - 1U)) != 0U || previous != 0U) {
        return KEYPAD_TOUCH_INVALID;
    }
    unsigned electrode = (unsigned)__builtin_ctz(current);
    if (out_key != NULL) *out_key = KEYPAD_ELECTRODE_MAP[electrode];
    return KEYPAD_TOUCH_KEY_DOWN;
}
```

`keypad_session_feed` accepts characters only after `*`, clears on a second `*`, rejects overflow, submits only a nonempty digit token on `#`, copies into `keypad_submission_t`, and securely clears the session after submit/cancel/timeout.

- [ ] **Step 4: Run the new and existing host tests GREEN**

```bash
cmake --build /tmp/access-node-tests
ctest --test-dir /tmp/access-node-tests --output-on-failure
```

Expected: all suites pass, including `keypad_pin_tests`.

- [ ] **Step 5: Commit the pure input unit**

```bash
git add node_rfid_finger_print/include/keypad_input.h node_rfid_finger_print/src/keypad_input.c node_rfid_finger_print/test/test_keypad_pin.c node_rfid_finger_print/test/CMakeLists.txt
git commit -m "feat(access): add bounded keypad input state machine"
```

### Task 2: Shared I2C owner and MPR121 IRQ-deferred driver

**Files:**
- Create: `node_rfid_finger_print/include/access_i2c_bus.h`
- Create: `node_rfid_finger_print/src/access_i2c_bus.c`
- Create: `node_rfid_finger_print/include/mpr121_keypad.h`
- Create: `node_rfid_finger_print/src/mpr121_keypad.c`
- Modify: `node_rfid_finger_print/include/board_pins.h`
- Modify: `node_rfid_finger_print/include/display_ssd1306.h`
- Modify: `node_rfid_finger_print/src/display_ssd1306.c`
- Modify: `node_rfid_finger_print/src/main.c`

**Interfaces:**
- Produces: `bool access_i2c_bus_init(void)`, `i2c_master_bus_handle_t access_i2c_bus_handle(void)`, and `void access_i2c_bus_shutdown(void)`.
- Produces: `bool display_ssd1306_init(i2c_master_bus_handle_t bus)`; the display no longer calls `i2c_new_master_bus`.
- Produces: `bool mpr121_keypad_init(i2c_master_bus_handle_t bus, QueueHandle_t output_queue)` and `void mpr121_keypad_task(void *)`.
- Consumes: `keypad_decode_touch` from Task 1 and emits `keypad_key_event_t { char key; int64_t observed_at_ms; }`.

- [ ] **Step 1: Extend compile-time pin ownership and add register-contract tests**

Add GPIO6 to `BOARD_USED_GPIO_MASK`, raise the expected unique GPIO count, and add:

```c
#define BOARD_KEYPAD_IRQ_GPIO GPIO_NUM_6
#define BOARD_KEYPAD_I2C_ADDR 0x5A
#define BOARD_KEYPAD_TOUCH_MASK 0x0FFFU
```

In `test_keypad_pin.c`, use a fake register transport to assert that initialization writes soft reset `0x63` to register `0x80`, verifies configuration register `0x5D == 0x24`, enters stop mode before threshold/config writes, configures all 12 electrodes, and starts run mode only after every write succeeds.

- [ ] **Step 2: Verify the register tests fail**

```bash
cmake --build /tmp/access-node-tests --target keypad_pin_tests
/tmp/access-node-tests/keypad_pin_tests
```

Expected: failure because `mpr121_configure` is undefined.

- [ ] **Step 3: Implement the bus and device adapters**

`access_i2c_bus_init` creates one bus with GPIO8/GPIO9, default clock source, glitch filter 7, and internal pull-ups enabled as a fallback. `display_ssd1306_init` receives the bus and registers only its panel device. `mpr121_keypad_init` registers address `0x5A`, configures touch/release thresholds and debounce, and configures GPIO6 as falling-edge input.

The ISR is IRAM-safe and limited to:

```c
static void IRAM_ATTR keypad_irq(void *arg)
{
    BaseType_t woken = pdFALSE;
    vTaskNotifyGiveFromISR((TaskHandle_t)arg, &woken);
    if (woken) portYIELD_FROM_ISR();
}
```

The task performs I2C reads, calls `keypad_decode_touch`, and sends only valid key-down events to a bounded queue. It applies bounded retry/backoff after I2C failure and never touches relay state.

- [ ] **Step 4: Run host tests and compile the ESP image**

```bash
ctest --test-dir /tmp/access-node-tests --output-on-failure
pio run --project-dir node_rfid_finger_print -e esp32-s3-devkitc-1
```

Expected: host tests pass; PlatformIO build succeeds with one I2C bus creator and board pin assertions.

- [ ] **Step 5: Commit shared bus and driver integration**

```bash
git add node_rfid_finger_print/include/access_i2c_bus.h node_rfid_finger_print/src/access_i2c_bus.c node_rfid_finger_print/include/mpr121_keypad.h node_rfid_finger_print/src/mpr121_keypad.c node_rfid_finger_print/include/board_pins.h node_rfid_finger_print/include/display_ssd1306.h node_rfid_finger_print/src/display_ssd1306.c node_rfid_finger_print/src/main.c
git commit -m "feat(access): share I2C bus with MPR121 keypad"
```

### Task 3: PIN verifier, lockouts, and administrative session policy

**Files:**
- Create: `node_rfid_finger_print/include/pin_policy.h`
- Create: `node_rfid_finger_print/src/pin_policy.c`
- Create: `node_rfid_finger_print/include/pin_store.h`
- Create: `node_rfid_finger_print/src/pin_store.c`
- Extend: `node_rfid_finger_print/test/test_keypad_pin.c`

**Interfaces:**
- Produces: `pin_policy_submit(pin_policy_t *, keypad_submission_t *, int64_t now_ms, pin_action_t *)`.
- Produces: `pin_policy_tick(pin_policy_t *, int64_t now_ms, pin_action_t *)` and `pin_policy_cancel(pin_policy_t *)`.
- Produces: `pin_store_load`, `pin_store_set_master`, `pin_store_set_door`, `pin_store_set_visitor`, `pin_store_verify`, `pin_store_consume_visitor`, and `pin_store_clear_pin_state`.
- Consumes: `pin_store_ops_t` callbacks for host fakes and NVS/mbedTLS in production.

- [ ] **Step 1: Write failing policy and rate-limit tests**

```c
static void test_admin_command_requires_master(void)
{
    fake_pin_store_t store = fake_pin_store("12345678", "1234643");
    pin_policy_t policy;
    pin_policy_init(&policy, fake_pin_ops(&store));
    assert(submit(&policy, "000", 0).kind == PIN_ACTION_PROMPT_MASTER);
    assert(submit(&policy, "1234643", 10).kind == PIN_ACTION_ADMIN_DENIED);
    assert(submit(&policy, "000", 20).kind == PIN_ACTION_PROMPT_MASTER);
    assert(submit(&policy, "12345678", 30).kind == PIN_ACTION_ENROLL_RFID);
}

static void test_door_lockout_survives_policy_reinit(void)
{
    fake_pin_store_t store = fake_pin_store("12345678", "1234643");
    for (int i = 0; i < 5; ++i) assert(door_attempt(&store, "999999", i) == PIN_DENIED);
    pin_policy_t rebooted;
    pin_policy_init(&rebooted, fake_pin_ops(&store));
    assert(door_attempt_at(&rebooted, "1234643", 1000) == PIN_LOCKED);
    assert(door_attempt_at(&rebooted, "1234643", 60000) == PIN_GRANTED);
}
```

Also cover all command tokens, double entry, mismatch, timeout, disable/enable, visitor consume-on-success, generic denial messages, and buffer clearing.

- [ ] **Step 2: Run RED**

```bash
cmake --build /tmp/access-node-tests --target keypad_pin_tests
/tmp/access-node-tests/keypad_pin_tests
```

Expected: compilation fails on missing `pin_policy.h`.

- [ ] **Step 3: Implement pure policy and ESP NVS/KDF adapter**

The policy has explicit states `PIN_IDLE`, `PIN_WAIT_MASTER`, `PIN_WAIT_NEW_FIRST`, `PIN_WAIT_NEW_CONFIRM`, `PIN_WAIT_PRESENTATION`, and `PIN_ADMIN_ACTIVE`. It never stores an unbounded string.

`pin_store.c` stores versioned records with random 16-byte salt, 32-byte verifier, PBKDF2 iteration count, enabled flag, consecutive failure count, and absolute cooldown deadline. Derivation uses PBKDF2-HMAC-SHA256 with a stored format version and domain tag, calibrated once to 200–400 ms and clamped to a documented minimum. Comparison is constant-time. Every secret buffer is cleared through a non-optimizable secure-clear helper.

NVS write order is new record, commit, reload/validate, then in-memory activation. Corrupt records deny only the affected PIN method. `pin_store_clear_pin_state` deletes PIN namespaces only and never accesses RFID/fingerprint keys.

- [ ] **Step 4: Run GREEN and ESP compile**

```bash
ctest --test-dir /tmp/access-node-tests --output-on-failure
pio run --project-dir node_rfid_finger_print -e esp32-s3-devkitc-1
```

Expected: all host suites and firmware build pass.

- [ ] **Step 5: Commit PIN policy/storage**

```bash
git add node_rfid_finger_print/include/pin_policy.h node_rfid_finger_print/src/pin_policy.c node_rfid_finger_print/include/pin_store.h node_rfid_finger_print/src/pin_store.c node_rfid_finger_print/test/test_keypad_pin.c
git commit -m "feat(access): add secure local PIN policy"
```

### Task 4: Physical master bootstrap, recovery, OLED prompts, and main orchestration

**Files:**
- Create: `node_rfid_finger_print/include/admin_button.h`
- Create: `node_rfid_finger_print/src/admin_button.c`
- Delete after replacement: `node_rfid_finger_print/include/fingerprint_button.h`
- Delete after replacement: `node_rfid_finger_print/src/fingerprint_button.c`
- Modify: `node_rfid_finger_print/include/display_ssd1306.h`
- Modify: `node_rfid_finger_print/src/display_ssd1306.c`
- Modify: `node_rfid_finger_print/src/main.c`
- Modify: `node_rfid_finger_print/test/test_fingerprint_maintenance.c`
- Extend: `node_rfid_finger_print/test/test_keypad_pin.c`

**Interfaces:**
- Produces: `admin_button_poll(admin_button_t *, bool gpio5, bool gpio0, int64_t now_us)` returning setup, recovery, or no action.
- Consumes: keypad queue and `pin_policy` actions in `access_ui_task`.
- Produces: redacted OLED functions such as `display_ssd1306_show_pin_prompt(size_t bullets)`, `show_admin_locked`, `show_keypad_fault`, and command progress screens.

- [ ] **Step 1: Replace old button expectations with approved physical policy tests**

Test that GPIO5 held eight seconds fires setup only when no master exists, GPIO5+GPIO0 held 15 seconds at startup fires recovery once, held-at-boot single GPIO5 does not accidentally enroll a fingerprint, glitches do not fire, and a recovery action requests relay OFF before clearing PIN state.

- [ ] **Step 2: Run RED against the old fingerprint button FSM**

```bash
cmake --build /tmp/access-node-tests --target keypad_pin_tests fingerprint_maintenance_tests
ctest --test-dir /tmp/access-node-tests --output-on-failure
```

Expected: new admin-button tests fail because the old three-second enrollment behavior remains.

- [ ] **Step 3: Integrate queues and UI without expanding relay authority**

Create a bounded keypad event queue in `app_main`. Initialize relay first, then NVS/credential/PIN stores, shared I2C, UI task, keypad task, RFID task, fingerprint task, and network/Mesh tasks. `access_ui_task` owns `keypad_session_t` and `pin_policy_t`; it converts `PIN_ACTION_UNLOCK` into the existing credential/relay queue and converts `PIN_ACTION_FORCE_LOCK` into `relay_force_off` through the existing owner API.

On any valid first key event, enqueue a redacted Mesh activity notification. Never format the digit into a log statement. OLED prompts use bullet counts and generic results.

- [ ] **Step 4: Verify host tests, compile, and scan logs statically**

```bash
ctest --test-dir /tmp/access-node-tests --output-on-failure
pio run --project-dir node_rfid_finger_print -e esp32-s3-devkitc-1
rg -n "PIN=%|key=%c|digits|master_pin|door_pin" node_rfid_finger_print/src node_rfid_finger_print/include
```

Expected: tests/build pass; the scan finds declarations or redacted state only, no secret-format logging.

- [ ] **Step 5: Commit physical policy and integration**

```bash
git add node_rfid_finger_print/include/admin_button.h node_rfid_finger_print/src/admin_button.c node_rfid_finger_print/include/display_ssd1306.h node_rfid_finger_print/src/display_ssd1306.c node_rfid_finger_print/src/main.c node_rfid_finger_print/test/test_fingerprint_maintenance.c node_rfid_finger_print/test/test_keypad_pin.c node_rfid_finger_print/include/fingerprint_button.h node_rfid_finger_print/src/fingerprint_button.c
git commit -m "feat(access): gate administration with physical master PIN"
```

### Task 5: Grouped 6-capture plus 2-verification fingerprint workflow

**Files:**
- Create: `node_rfid_finger_print/include/fingerprint_group_enrollment.h`
- Create: `node_rfid_finger_print/src/fingerprint_group_enrollment.c`
- Modify: `node_rfid_finger_print/include/credential_store.h`
- Modify: `node_rfid_finger_print/src/credential_store.c`
- Modify: `node_rfid_finger_print/include/fingerprint_maintenance.h`
- Modify: `node_rfid_finger_print/src/fingerprint_maintenance.c`
- Modify: `node_rfid_finger_print/src/main.c`
- Extend: `node_rfid_finger_print/test/test_fingerprint_maintenance.c`

**Interfaces:**
- Produces: `fingerprint_group_enroll(const fingerprint_group_ops_t *, fingerprint_group_result_t *)`.
- Produces: `credential_store_enroll_fingerprint_group`, `credential_store_delete_fingerprint_group`, and `credential_store_find_fingerprint_group`.
- Consumes: existing `tzm1026_enroll_3c3r`, user-count/unused-ID/delete/match operations, OLED callback, and relay-force-OFF callback.

- [ ] **Step 1: Write failing happy-path and rollback tests**

The happy fake sequence allocates page IDs 10 and 11, completes two 3C3R runs, verifies outer and inner presentations against either page, commits one group, and leaves relay OFF. Additional tests assert duplicate Template B requires explicit confirmation, cancellation deletes Template A, second-template NVS failure deletes both module users, verification failure deletes both, and failed rollback leaves a non-authorizing partial-fault record.

```c
assert(result.status == FP_GROUP_SUCCESS);
assert(result.page_ids[0] == 10U && result.page_ids[1] == 11U);
assert(fake.enroll_calls == 2U);
assert(fake.verify_calls == 2U);
assert(fake.relay_force_off_calls >= 1U);
```

- [ ] **Step 2: Run RED**

```bash
cmake --build /tmp/access-node-tests --target fingerprint_maintenance_tests
/tmp/access-node-tests/fingerprint_maintenance_tests
```

Expected: missing grouped-enrollment symbols.

- [ ] **Step 3: Implement transaction orchestration and versioned group storage**

Use a maximum two-page group record. Store only HMAC page identifiers plus an opaque group ID; never store raw templates. Make newly written IDs non-authorizing until both module verification and NVS reload succeed. Duplicate Template B returns `FP_GROUP_NEEDS_DEGRADED_CONFIRMATION`; only a subsequent `#` commits verified Template A. `*` deletes it. Deletion by a presented member resolves and deletes the entire group.

- [ ] **Step 4: Run the complete firmware host suite and image build**

```bash
ctest --test-dir /tmp/access-node-tests --output-on-failure
pio run --project-dir node_rfid_finger_print -e esp32-s3-devkitc-1
```

Expected: pass. Physical enable flag remains false until Task 7 evidence.

- [ ] **Step 5: Commit grouped enrollment**

```bash
git add node_rfid_finger_print/include/fingerprint_group_enrollment.h node_rfid_finger_print/src/fingerprint_group_enrollment.c node_rfid_finger_print/include/credential_store.h node_rfid_finger_print/src/credential_store.c node_rfid_finger_print/include/fingerprint_maintenance.h node_rfid_finger_print/src/fingerprint_maintenance.c node_rfid_finger_print/src/main.c node_rfid_finger_print/test/test_fingerprint_maintenance.c
git commit -m "feat(access): add verified fingerprint coverage groups"
```

### Task 6: Versioned BLE Mesh access vendor protocol

**Files:**
- Create: `node_rfid_finger_print/include/access_mesh_protocol.h`
- Create: `node_rfid_finger_print/src/access_mesh_protocol.c`
- Modify: `node_rfid_finger_print/include/ble_mesh_handler.h`
- Modify: `node_rfid_finger_print/src/ble_mesh_handler.c`
- Modify: `node_rfid_finger_print/src/main.c`
- Extend: `node_rfid_finger_print/test/test_access_security.c`

**Interfaces:**
- Produces: fixed codecs for opcode bytes `0x03` through `0x09`, all with protocol version `1`.
- Produces: `ble_mesh_handler_publish_keypad_activity(uint32_t boot_id, uint32_t sequence, uint8_t flags)`.
- Produces callback registration `ble_mesh_handler_set_access_callback(access_mesh_rx_cb_t, void *)` for bounded decoded inbound messages.
- Consumes: Mesh AppKey binding/publication configured by SmartHomeSystem; never accepts plaintext digits.

- [ ] **Step 1: Add failing binary codec tests**

```c
static void test_keypad_activity_vector(void)
{
    uint8_t out[ACCESS_MESH_KEYPAD_ACTIVITY_SIZE];
    assert(access_mesh_encode_keypad_activity(0x11223344U, 0x55667788U, 1U,
                                               out, sizeof(out)));
    const uint8_t expected[] = {1, 0x11,0x22,0x33,0x44, 0x55,0x66,0x77,0x88, 1};
    assert(memcmp(out, expected, sizeof(expected)) == 0);
}
```

Cover every exact length, unknown version, extra/truncated bytes, reserved flags, challenge nonce size, maximum assertion size, duplicate event ID, and absence of digit fields.

- [ ] **Step 2: Run RED**

```bash
cmake --build /tmp/access-node-tests --target access_security_tests
/tmp/access-node-tests/access_security_tests
```

Expected: missing `access_mesh_protocol.h`.

- [ ] **Step 3: Implement codecs and Mesh publication/receive routing**

Extend the vendor opcode table while preserving `0x01`/`0x02`. Allocate bounded publication storage for segmented messages. Mesh callbacks validate opcode/version/length and enqueue decoded messages; they do not perform crypto verification, NVS, camera policy, or relay work in callback context. Publish exactly one keypad activity per framed session with bounded retransmission.

- [ ] **Step 4: Run host tests and ESP build**

```bash
ctest --test-dir /tmp/access-node-tests --output-on-failure
pio run --project-dir node_rfid_finger_print -e esp32-s3-devkitc-1
```

Expected: all pass; existing provisioning configuration remains compatible.

- [ ] **Step 5: Commit Mesh protocol support**

```bash
git add node_rfid_finger_print/include/access_mesh_protocol.h node_rfid_finger_print/src/access_mesh_protocol.c node_rfid_finger_print/include/ble_mesh_handler.h node_rfid_finger_print/src/ble_mesh_handler.c node_rfid_finger_print/src/main.c node_rfid_finger_print/test/test_access_security.c
git commit -m "feat(access): publish redacted keypad events over mesh"
```

### Task 7: Documentation, full verification, and hardware-gated handoff

**Files:**
- Modify: `node_rfid_finger_print/docs/HARDWARE_RUNTIME.md`
- Modify: `node_rfid_finger_print/docs/CREDENTIAL_STORE.md`
- Modify: `node_rfid_finger_print/docs/TM1026M_SERIAL_EVIDENCE.md` only with newly observed evidence
- Modify: `node_rfid_finger_print/test/README.md`

**Interfaces:**
- Consumes: Tasks 1–6.
- Produces: exact wiring, command reference, recovery procedure, build/test commands, and physical validation checklist.

- [ ] **Step 1: Run clean bounded host verification**

```bash
rm -rf /tmp/access-node-tests
cmake -S node_rfid_finger_print/test -B /tmp/access-node-tests
cmake --build /tmp/access-node-tests
ctest --test-dir /tmp/access-node-tests --output-on-failure
```

Expected: every named suite passes; no suite is absent or skipped.

- [ ] **Step 2: Build the actual ESP32-S3 firmware**

```bash
pio run --project-dir node_rfid_finger_print -e esp32-s3-devkitc-1
```

Expected: successful image build and authoritative board pin static assertions.

- [ ] **Step 3: Update operator documentation with exact safe boundaries**

Document GPIO8/GPIO9/GPIO6 wiring, 3.3 V requirement, all command sequences, lockouts, two-button recovery, no-digit logging, fingerprint degraded confirmation, BLE Mesh offline behavior, and the distinction between host/build success and hardware proof.

- [ ] **Step 4: Commit the verified Phase 1 documentation**

```bash
git add node_rfid_finger_print/docs/HARDWARE_RUNTIME.md node_rfid_finger_print/docs/CREDENTIAL_STORE.md node_rfid_finger_print/test/README.md
git commit -m "docs(access): document keypad and PIN operations"
```

- [ ] **Step 5: Stop at the hardware gate if the module is unavailable**

Before claiming runtime success, require an I2C scan showing MPR121 and OLED together, twelve-pad mapping evidence, Wi-Fi-off Mesh publication evidence, and TM1026M serial enrollment/match evidence. Do not enable undocumented fingerprint outcomes or flash an unresolved serial target.
