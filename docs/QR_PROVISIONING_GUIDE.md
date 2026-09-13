# 🔐 SmartHome QR Code & Sealed BLE Mesh Wi-Fi Provisioning Guide

## 1. Overview & Architectural Philosophy

This document specifies the end-to-end architecture, cryptographic design, display formatting, and verification procedures for **Zero-Plaintext Wi-Fi Provisioning** in the Smart Home Ecosystem.

### 🛡️ Core Security Principles

1. **Zero Plaintext on Air or in Logs:** Wi-Fi SSID and Password are **never** transmitted in plaintext over BLE, Wi-Fi, or UART logs.
2. **Ephemeral In-Memory Secrets:** The 16-byte Static OOB secret is generated using a hardware true random number generator (`esp_fill_random`), kept exclusively in RAM during a 120-second pairing window, and zeroized immediately upon completion, cancellation, or timeout.
3. **Hardware Display Channel as OOB Vector:** The OOB secret is conveyed to the Gateway exclusively through physical optical scan of the Node's display (SSD1306 OLED / ST7789 TFT) via the Gateway's camera.
4. **Authenticated Encryption:** Wi-Fi credentials are encrypted using **AES-256-GCM** with a key derived via **HKDF-SHA256**. Any tampering with ciphertext, nonce, tag, or AAD causes fail-closed rejection.
5. **No Cloud Dependency:** The provisioning pipeline functions completely offline with zero external cloud or Google Play Services dependency.

---

## 2. Cryptographic Specification & Wire Formats

### A. Key Derivation (HKDF-SHA256, RFC 5869)

$$\text{PRK} = \text{HMAC-SHA256}(\text{Key} = \text{node\_uuid}\ [16\text{B}],\ \text{Data} = \text{oob\_secret}\ [16\text{B}])$$

$$K_{\text{seal}} = \text{HMAC-SHA256}(\text{Key} = \text{PRK},\ \text{Data} = \text{"smarthome-wifi-seal-v1"} \parallel 0x01)$$

- **IKM (Input Keying Material):** 16-byte random Static OOB secret.
- **Salt:** 16-byte Device UUID (`node_uuid`).
- **Info:** `"smarthome-wifi-seal-v1"` (ASCII UTF-8 string).
- **Length ($L$):** 32 bytes (256 bits).

---

### B. QR Code Alphanumeric Payload Format

The QR Code rendered on the Node's display encodes an alphanumeric string adhering to:

$$\text{Format:}\quad \mathbf{SH1:<TYPE>:<NODEID>:<BASE32\_OOB>}$$

| Field | Size | Example | Description |
|---|---|---|---|
| Prefix | 3 chars | `SH1` | Smart Home Provisioning Protocol v1 |
| Type | 3 chars | `ACC` / `ENV` | Node Type (`ACC` = Access Control, `ENV` = Environment Sensor) |
| Node ID | 1–20 chars | `NODE-ACCESS-01` | Alphanumeric unique node identifier |
| Base32 OOB | 26 chars | `MZXW6YTBOJUW4ZY3IFBEGRCFI4` | RFC 4648 Base32 encoded 16-byte OOB secret ($130\text{ bits} \to 16\text{ bytes} + 2\text{ padding bits}$) |

---

### C. Sealed Config Payload Wire Format (`OP_SET_CONFIG`, Opcode `0x01`)

The Vendor Model `OP_SET_CONFIG` message payload:

```
+---------------+------------------+------------------------------+-------------------+
| Version (1B)  |   Nonce (12B)    |  Ciphertext (N bytes)        |  GCM Tag (16B)    |
|    0x02       |  Random bytes    |  AES-256-GCM Encrypted Data  |  Auth Tag         |
+---------------+------------------+------------------------------+-------------------+
```

- **Version:** `0x02` (v2 Sealed Config).
- **Nonce:** 12 cryptographically secure random bytes.
- **AAD (Additional Authenticated Data):** `node_uuid` (16 bytes) — the node's Mesh
  device UUID, byte-for-byte identical to `dev_uuid` on the ESP32. This binds the
  ciphertext to one specific node: a sealed payload replayed at a different node
  fails the GCM tag check. Verified in `MeshConfigSealer.kt` (`cipher.updateAAD(aad)`,
  `aad = nodeUuid.copyOf()`) and in `prov_seal_open(seal_key, dev_uuid, sizeof(dev_uuid), ...)`
  at `node_rfid_finger_print/src/ble_mesh_handler.c`.

> **Design decision (owner, 2026-08-23): AAD stays `node_uuid` alone.**
> Adding `session_id` to the AAD was considered and deliberately rejected. The
> current construction is not a vulnerability: each pairing session derives a fresh
> key from a fresh Static OOB secret via HKDF salted with `node_uuid`, and the
> 120 s pairing window plus single-use OOB already bound a sealed payload to one
> session. A future reader should treat this as a settled choice, not an open bug.
- **Plaintext Format:**
  $$\text{ssid} \parallel 0x00 \parallel \text{password} \parallel 0x00 \parallel \text{gateway\_ip} \parallel 0x00 \parallel \text{node\_id} \parallel 0x00 \parallel \text{room\_id} \parallel 0x00 \parallel \text{auth\_key} \parallel 0x00$$
- **Overhead:** $1 + 12 + 16 = 29\text{ bytes}$.

---

## 3. Node Display Rendering & Quiet Zones

### A. Access Node (`node_rfid_finger_print`) — SSD1306 OLED (128×64)

- **Display Resolution:** $128 \times 64$ pixels monochrome.
- **QR Code Version:** Version 3 ($29 \times 29$ modules, ECC Medium). The encoder caps at **version 6**; versions 7+ require the two $6 \times 3$ version information blocks, which it does not draw, and the larger scratch buffers overflowed the display task stacks.
- **Module Scaling:** 2 pixels per module ($58 \times 58$ pixels).
- **Horizontal Centering:** $X_0 = (128 - 58) / 2 = 35\text{ px}$.
- **Vertical Centering:** $Y_0 = (64 - 58) / 2 = 3\text{ px}$.
- **Quiet Zone:** $\ge 4$ modules ($35\text{ px} \ge 8\text{ px}$).

### B. Environment Node (`node_sensor_enviroment`) — ST7789 TFT (240×240)

- **Display Resolution:** $240 \times 240$ pixels 16-bit RGB565.
- **QR Code Version:** Version 3 ($29 \times 29$ modules, ECC Medium). The encoder caps at **version 6**; versions 7+ require the two $6 \times 3$ version information blocks, which it does not draw, and the larger scratch buffers overflowed the display task stacks.
- **Module Scaling:** 6 pixels per module ($174 \times 174$ pixels).
- **Horizontal Centering:** $X_0 = (240 - 174) / 2 = 33\text{ px}$.
- **Vertical Centering:** $Y_0 = (240 - 174) / 2 = 33\text{ px}$.
- **Header Text:** `"SCAN QR TO PAIR"` centered at $Y = 12$.
- **Footer Text:** `"SMART HOME PAIRING"` centered at $Y = 218$.

---

## 4. Pairing State Machine (`pairing_fsm`)


### Pairing triggers

| Trigger | Nodes | Notes |
|---|---|---|
| Unprovisioned boot | both | Started by the task that owns the display, **after** `ble_mesh_handler_init()` returns. Starting it in `app_main` leaves `display_qr` and `enable_beacon` unregistered, so the generated OOB would be discarded. |
| **BOOT button held 5 s** (`PAIRING_BUTTON_HOLD_MS`) | both | Works on a provisioned node too, so a node can be moved to another network without erasing NVS. On the access node the same button opens the RFID enrollment window at 3 s and *escalates* to QR pairing at 5 s, cancelling the enrollment window. A button already held at the first sample never fires until released, so a stuck BOOT pin cannot open pairing windows by itself. |
| `*010#` on the keypad | access node only | — |

`pairing_fsm_start()` fails closed in three distinct ways, and all three end with the
Static OOB zeroized and the FSM back in `PAIRING_STATE_IDLE`:

| Condition | Behaviour |
|---|---|
| `display_qr` or `enable_beacon` unregistered | returns `false` and logs, rather than opening a window nobody can complete |
| `prov_qr_format()` fails (encoder overflow / bad node id) | returns `false`; `s_oob_secret` **and** the Base32 scratch buffer are wiped |
| **`display_qr` returns `false`** (panel absent, I2C/SPI failure) | returns `false` **before** `enable_beacon` is ever called |

That last case is the reason `pairing_display_qr_fn_t` returns `bool`. The display is the
*only* channel that carries the OOB to the operator. Advertising the unprovisioned beacon
with a secret nobody can read burns the whole 120 s window, shows the gateway a device it
can never authenticate against, and gives the operator no signal beyond one log line.
Observed on hardware: with the OLED unplugged the access node logged "QR could not be
rendered" and then advertised anyway. It now emits

```
E BLE_MESH_HANDLER: Pairing QR could not be rendered; pairing not started until the display recovers
E PAIRING_FSM: pairing aborted: QR could not be rendered, no beacon started
W ACCESS_NODE: QR pairing could not start; hold BOOT for 5 s to retry
```

and starts no beacon. Regression coverage: `test_start_aborts_when_the_qr_cannot_be_rendered()`
in `test/test_pairing_flow.c` on **both** nodes.

The Base32 form of the OOB in `qr_buf` is zeroized on every exit path including the
successful one — once the renderer has copied it out, a stale copy on the task stack is
just another place the secret can be read from.

### Stack/application provisioning state reconciliation

The BLE Mesh stack keeps its own provisioning record (NetKey, AppKey, unicast
address) in the `mesh_core` NVS namespace, separate from the application config
blob. `mesh_prov_decide()` (`include/mesh_prov_state.h`) reconciles them at
`ble_mesh_handler_init()`:

| Stack record | Address valid | App config | Action |
|---|---|---|---|
| absent | — | — | IDLE — wait for a pairing trigger |
| present | no | — | RESET — `esp_ble_mesh_node_local_reset()` |
| present | yes | absent | RESET — orphaned record |
| present | yes | present | KEEP — resume as provisioned |

An orphaned stack record is not harmless: `esp_ble_mesh_node_prov_enable()`
answers `-EALREADY`, the node stops advertising the unprovisioned beacon, and it
becomes impossible to pair while still displaying a QR. It also keeps the
NetKey/AppKey of a superseded pairing session alive. See
`test_mesh_prov_state.c`.

```mermaid
stateDiagram-v2
    [*] --> UNPROVISIONED_IDLE
    UNPROVISIONED_IDLE --> PAIRING_ACTIVE: Boot (if unprovisioned, deferred until BLE Mesh is up)
    UNPROVISIONED_IDLE --> PAIRING_ACTIVE: BOOT button held 5 s
    UNPROVISIONED_IDLE --> PAIRING_ACTIVE: *010# Keypad (access node)
    PROVISIONED --> PAIRING_ACTIVE: BOOT button held 5 s (re-pair to a new network)
    PAIRING_ACTIVE --> PAIRING_ACTIVE: 120s Countdown Tick
    PAIRING_ACTIVE --> UNPROVISIONED_IDLE: Timeout (120s) -> Zeroize OOB
    PAIRING_ACTIVE --> PROVISIONED: OP_SET_CONFIG Success -> Zeroize OOB -> NVS Save -> Restart
    PROVISIONED --> [*]
```

---

## 4b. Node HTTP API authentication (access node, port 80)

Every `/api/*` endpoint on the access node now requires the same
HMAC-SHA256 + timestamp + nonce authentication the node itself uses for
telemetry ingest (`ingest_auth.c` / `IngestAuthenticator.kt`):

| Header | Value |
|---|---|
| `X-Auth-Timestamp` | Unix epoch seconds, decimal ASCII |
| `X-Auth-Nonce` | 32 lowercase hex chars from the gateway's `SecureRandom` |
| `X-Auth-Signature` | lowercase hex HMAC-SHA256 over `"<timestamp>\n<nonce>\n"` + raw body, keyed with `auth_key` (= `ingest_hmac_secret`) |

`http_auth.c` verifies all three, rejects timestamps outside ±300 s of the
node clock, and records nonces in a 32-entry ring so replays inside the
window fail. Every failure mode answers **403** with no side effect, and the
node fails closed when the key is absent or the clock is not yet SNTP-synced.
This closes the previous state where any device on the LAN could open the
door relay via `POST /api/control` or wipe the allowlist.

`/api/credentials` responses are assembled by `credential_json.c` with
clamped appends; the buffer is sized from `credential_json_max_size()` and a
document that does not fit is answered 500, never sent truncated. (The
previous `offset += snprintf(buf + offset, SIZE - offset, ...)` heap
overflow is covered by the ASan/UBSan `credential_json_tests`.)

The access node's PIN store ships with **no default PINs**: `pin_store_init`
no longer bootstraps `123456`/`1234`, and the hardcoded `1234`/`123456`
bypass in the credentials-delete handler is removed. Absent slots deny all
PIN entry until the operator creates a master PIN with the keypad's
first-run `*004#` flow (the only command reachable while no master exists).

---

## 5. Gateway Implementation & UI Flow

### A. In-Process ZXing QR Scanner (`QrCodeScanner.kt`)

- Uses pure Java `zxing:core:3.5.3` with zero native or Google Play Services dependencies.
- Operates directly on the camera Y-plane (`PlanarYUVLuminanceSource`) to avoid RGB conversion overhead.
- Decodes and validates `SH1:<TYPE>:<NODEID>:<BASE32_OOB>`.

### B. UI Integration (`SmartHomeApp.kt` & `RoomDetailScreen`)

- **"Quét QR thêm thiết bị" Button** in `RoomDetailScreen`.
- **Live Camera Viewfinder Dialog** with QR targeting box and manual fallback input.
- **Wi-Fi Credentials Dialog** with:
  - Masked password input field (`PasswordVisualTransformation`).
  - Strict in-memory `CharArray` processing.
  - Zeroization of password character arrays immediately after encryption.

---

## 6. Verification & Automated Test Suites

### A. Run Host Unit Tests (C/C++ & Kotlin)

```bash
# 1. Access Node Host Cryptographic & Base32 Tests  -> expect 15/15 passed
rm -rf /tmp/acc-tests
cmake -S node_rfid_finger_print/test -B /tmp/acc-tests
cmake --build /tmp/acc-tests -j8
ctest --test-dir /tmp/acc-tests --output-on-failure

# 2. Environment Node Host Cryptographic & Base32 Tests  -> expect 9/9 passed
rm -rf /tmp/env-tests
cmake -S node_sensor_enviroment/test -B /tmp/env-tests
cmake --build /tmp/env-tests -j8
ctest --test-dir /tmp/env-tests --output-on-failure

# 3. Android Gateway Cryptographic & ZXing Unit Tests
#    (MeshConfigSealerTest, QrCodeScannerTest, MeshVendorOpcodeTest)
(cd SmartHomeSystem && ./gradlew testDebugUnitTest)
```

> ⚠️ The Gradle project exists **only** to run these JVM unit tests and to let an IDE index
> the sources. The shipping build is Soong (`Android.bp`) — see
> [BUILD_AND_FLASH_GUIDE.md](BUILD_AND_FLASH_GUIDE.md) §1.3. `app/build.gradle`'s `res/`
> tree is a mirror of the real `res_smarthome/`; keep the two identical or the Soong build
> ships resources the Gradle tests never saw.

### B. Compile ESP32-S3 Firmware Images

```bash
# Compile Access Control Node Firmware
~/.platformio/penv/bin/pio run -d node_rfid_finger_print

# Compile Environment Sensor Node Firmware
~/.platformio/penv/bin/pio run -d node_sensor_enviroment
```

### C. Flash to Physical Hardware

```bash
# Confirm which board is on which port first — the mapping follows USB
# enumeration order. On the current bench: ttyACM0 = ACCESS, ttyACM1 = ENV.
~/.platformio/penv/bin/pio device list

# Flash Access Node
~/.platformio/penv/bin/pio run -d node_rfid_finger_print --target upload \
  --upload-port /dev/ttyACM0

# Flash Environment Node
~/.platformio/penv/bin/pio run -d node_sensor_enviroment --target upload \
  --upload-port /dev/ttyACM1
```

A good flash ends with `Wrote … at 0x00020000` and `Hash of data verified.`. If you see
`0x210000` instead, the upload-offset post-script in `platformio.ini` was removed: the
bootloader boots the `factory` partition at `0x20000`, so the flash "succeeds" while the
board keeps running the previous firmware.

### D. Confirm the QR actually appears

```bash
~/.platformio/penv/bin/pio device monitor -b 115200 --port /dev/ttyACM1
# then hold BOOT for 5 s. Expected:
#   I BLE_MESH_HANDLER: Pairing QR rendered on display
#   I PAIRING_FSM: Pairing started for NODE-ENV-01 (120s window)
#   I BLE_MESH_HANDLER: enabling provisioning bearers PB-ADV=1 PB-GATT=1
```

`qr_text` itself is never logged — it carries the Base32 Static OOB. Only the outcome is
reported, so a window that silently shows nothing stays distinguishable from one the
gateway simply has not scanned yet.

---

## 7. Security Audit Checklist

- [x] All hardcoded plaintext credentials ("Minh Chau" / "bella2014") removed from codebase.
- [x] Unprovisioned nodes fail-closed without network transmission.
- [x] HKDF-SHA256 key derivation verified against RFC 5869 test vectors.
- [x] AES-256-GCM authentication verified with 1-bit tampering detection across ciphertext, tag, nonce, and AAD.
- [x] Static OOB secret generated via hardware RNG (`esp_fill_random`) and wiped from RAM on timeout or completion.
- [x] Pure Java ZXing scanner integrated without Google Play Services.
- [x] Wi-Fi password inputs sanitized and zeroized via `CharArray`.
