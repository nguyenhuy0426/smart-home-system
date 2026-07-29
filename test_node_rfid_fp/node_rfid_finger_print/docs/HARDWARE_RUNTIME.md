# Hardware and runtime contract

## Final GPIO map

| Module | Signal | ESP32-S3 pin | Electrical note |
|---|---|---:|---|
| Relay module | IN/SIG | GPIO4 | GPIO-compatible module input only; never a bare coil |
| OLED | SDA | GPIO8 | OLED VCC = 3V3 |
| OLED | SCL | GPIO9 | OLED GND = GND |
| MFRC522 | CS/SDA/SS | GPIO10 | MFRC522 VCC = 3V3 |
| MFRC522 | MOSI | GPIO11 | SPI2 owner task |
| MFRC522 | SCK | GPIO12 | SPI2 owner task |
| MFRC522 | MISO | GPIO13 | SPI2 owner task |
| MFRC522 | RST/NRSTPD | GPIO14 | Active-low reset/power-down, positive-edge reset |
| TZM1026 pin 1 | V_TOUCH | 3V3 | Touch circuit supply; continuously powered |
| TZM1026 pin 2 | TOUCH_OUT | GPIO17 | Active-high with V_TOUCH = 3V3 |
| TZM1026 pin 3 | VCC | 3V3 | Fingerprint module supply |
| TZM1026 pin 4 | module TX | GPIO15 (ESP RX) | Module TX -> ESP32 UART1 RX |
| TZM1026 pin 5 | module RX | GPIO16 (ESP TX) | Module RX <- ESP32 UART1 TX |
| TZM1026 pin 6 | GND | GND | Common ground |
| RFID enrollment | BOOT button | GPIO0 | Active-low on-board button; unchanged |
| Fingerprint enrollment | external SIG | GPIO5 | Active-high module: released 0 V, pressed ~3.3 V, no internal pulls |

`include/board_pins.h` is the single source of truth. Its compile-time used-pin
mask must contain exactly 13 unique GPIOs; invalid output pins, duplicate
ownership, and invalid relay active levels fail the firmware build.
UART1 is fixed at 115200 baud, 8 data bits, no parity, and 1 stop bit (8N1).

## Relay electrical and safe-state rules

The firmware retains the existing active-high setting
(`CONFIG_ACCESS_RELAY_ACTIVE_LEVEL=1`), so GPIO4 low is the configured OFF
level. This is a configuration fact, not proof of the connected module's
electrical behavior. Before production use, check the relay module marking or
schematic, verify its required VCC, and observe/measure that GPIO4 low is OFF
and GPIO4 high is ON. Change the Kconfig value to `0` for an active-low module.
Do not power a 5 V-only module from 3V3 and never drive a relay coil directly.

`relay_init()` is the first application operation. It programs the inactive
output latch before enabling output mode, enables the matching internal bias,
starts one core-1 owner task, and registers a controlled-restart shutdown
handler. After startup, callers submit validated commands to a four-entry
queue; only the owner task writes GPIO4. The command policy is explicitly
idempotent: `HOLD_ON_WHILE_CARD_PRESENT`, `RELEASE_AFTER_5000_MS`, and
`FORCE_OFF`. Repeating HOLD while already held does not toggle the output or
become a sensor error. Repeating RELEASE does not extend its original deadline.
FORCE_OFF is inserted at the front and, if the queue is full, pending commands
are discarded so OFF wins. Only real ON/OFF transitions write and log GPIO4.

Firmware cannot control the ROM/reset interval before `app_main`. The module
input therefore also needs an external pull resistor to the inactive level if
an unintended reset-time pulse is safety-critical.

## OLED detection boundary

The display owner probes 7-bit addresses `0x3C` and `0x3D`; only an ACKing
address is used. A missing display, NACK, or stuck bus triggers bus reset,
teardown, and capped reinitialization backoff. Three consecutive draw failures
also tear down the instance.

I2C has no standard command that identifies SSD1306 versus SH1106. The current
build explicitly configures the ESP-IDF SSD1306 panel driver and logs
`controller_config=SSD1306 (not auto-detected)`. Controller identity must be
confirmed from the module marking/datasheet or by observing correct full-screen
rendering. The firmware does not silently claim that an ACK proves SSD1306.

## FreeRTOS ownership and core plan

The active sdkconfig is dual-core. ESP-IDF main, high-resolution timer,
Bluedroid, and Bluetooth controller tasks are configured on core 0. Local
hardware tasks are therefore pinned to core 1 to prevent BLE/Wi-Fi activity
from serializing the access path:

| Task | Priority | Stack | Core/affinity | Responsibility |
|---|---:|---:|---|---|
| `relay_owner` | 7 | 3072 | core 1 | only normal-runtime GPIO4 writer |
| `access_ui` | 6 | 6144 | core 1 | authorization, RFID enrollment, sole OLED owner, relay requests |
| `rfid` | 5 | 4096 | core 1 | exclusive SPI2/RC522 ownership and recovery |
| `fingerprint` | 5 | 4096 | exclusive UART1/touch/GPIO5 ownership, recognition, maintenance and recovery |
| `gateway_upload` | 3 | 5120 | unpinned | bounded HTTP work isolated from local tasks |
| `network_supervisor` | 2 | 4096 | unpinned | bounded asynchronous Wi-Fi/BLE startup retries |

Credential events use an eight-entry non-blocking queue. Gateway events use a
four-entry non-blocking queue. A one-element overwrite queue carries only the
latest fingerprint-maintenance screen from the fingerprint owner to
`access_ui`, so UART work never accesses I2C and only `access_ui` renders the
OLED. Overflow is logged and never blocks a reader. The relay uses its own
four-entry command queue with safety-prioritized OFF handling. Readiness and
maintenance mode use a FreeRTOS event group. A credential-store mutex protects
NVS/RAM allowlist updates, and an access-mode mutex prevents any RFID or
fingerprint grant from racing a maintenance operation. Buses are never shared
between owner tasks.

## RFID physical-card session policy

The MFRC522 owner runs an explicit state machine with states `IDLE`,
`DECISION_PENDING`, `AUTHORIZED_PRESENT`, `DENIED_PRESENT`,
`REMOVAL_DEBOUNCE`, `POST_REMOVAL_HOLD`, and `RECOVERING`. A valid 4/7/10-byte
UID creates one numbered physical presentation. Repeated reads of the same UID
produce no further authorization, display, log, audit, or relay action.

One `NO_CARD` starts, but cannot complete, removal. The reader must report a
continuously empty RF field for 500 ms using `esp_timer_get_time()`. A same-UID
read cancels the debounce. Any communication error breaks the continuous-empty
interval. A different UID before the empty boundary is an abnormal replacement:
the relay is forced OFF, the old session is discarded, and the reader must then
observe another continuously empty 500 ms before accepting a card.

For an authorized session, the relay is held continuously ON while the card is
present. At the confirmed empty boundary, the owner receives one
`RELEASE_AFTER_5000_MS`; the output remains ON for a further 5000 ms and then
transitions OFF once. A denied or enrollment session never turns the relay ON
and returns to `IDLE` immediately after its confirmed empty boundary.
Enrollment handles one physical card and leaves it latched as denied-present,
so removal is required before the newly stored credential can authorize.

Three consecutive timeout/collision/protocol/CRC/SPI failures force OFF,
deinitialize the MFRC522, and enter bounded recovery. Invalid UIDs, credential
or decision queue overflow, outcome queue overflow, abnormal replacement, and
release-scheduling failure follow the same fail-OFF principle. Recovery never
accepts a card until it has observed the 500 ms empty boundary.

The existing Task Watchdog is enabled with a 5-second timeout and both idle
tasks subscribed. Relay, access/UI, RFID, and fingerprint tasks also subscribe.
They reset it only after bounded queue waits, driver transactions, or sliced
backoff delays; no feed is inserted inside an unbounded busy loop. Stack
high-water marks are logged at task start and every 60 seconds.

## TZM1026 fixed-frame protocol and verification boundary

The BIOSEC/SFM protocol used here is one fixed eight-byte command/ACK frame:

```text
F5 CMD P1/Q1 P2/Q2 P3/Q3 00 XOR F5
```

`XOR` is the XOR of bytes 1 through 5 (the command through the reserved byte),
as defined by the matching SFM/TM1026M protocol. The parser requires exactly
eight bytes, start and end `0xF5`, reserved byte zero, a valid checksum, and an
ACK command matching the request. The streaming parser searches for `0xF5`,
retains partial frames, recovers from a false start by searching the rejected
candidate for a later `0xF5`, and continues past a structurally valid stale
command to a later queued response. Each UART wait accepts at most 32 bytes.
It separately classifies no bytes, partial frame, bad start, bad end, bad
reserved byte, bad checksum, wrong ACK command, UART error, or valid ACK.

Startup uses the TM1026M fast-handshake path rather than guessing a fixed
power-up delay. It repeatedly sends this unsupported command at approximately
10 ms intervals for at most 1000 ms:

```text
F5 FE 00 00 00 00 FE F5
```

A wake response is accepted only when it is a valid eight-byte frame with ACK
command `0xFE`, valid XOR, and Q3 `0x01` (`TA_FAIL`, the documented response to
an unsupported command). The driver then queries the ESP-IDF UART RX-buffer
length and calls `uart_flush_input()` to clear RX-only stale data. It sends
exactly one synchronization command:

```text
F5 FD 00 00 00 00 FD F5
```

Synchronization normally succeeds only if a valid matching `0xFD` ACK with Q3
`0x01` arrives within 30 ms. The connected module reproducibly returns Q3
`0x00`, so `CONFIG_ACCESS_TZM1026_FD_Q3_ZERO_COMPAT` provides one narrowly
scoped compatibility rule. When enabled, Q3 `0x00` is accepted only if the
entire received response is exactly eight bytes, both markers are `0xF5`, the
reserved byte is `0x00`, XOR is valid, and the ACK command is exactly `0xFD`.
No other status or malformed/noisy response is accepted. No functional command
is sent unless both handshake responses pass their applicable framing,
checksum, command, and status validation.

Only after synchronization does startup send the harmless get-user-count
probe:

```text
F5 09 00 00 00 00 09 F5
```

The probe is issued immediately after either the standard or compatible `0xFD`
response. Its timeout is 800 ms. A successful matching `0x09` ACK returns the
user count in Q1/Q2 and status `0x00` in Q3. Counts above the protocol's
12-bit user-ID range are implausible and rejected. Any other Q3 value is also
rejected. Fingerprint READY is withheld until this probe passes.

After a successful probe, command `0x0C` is sent only while the active-high
TOUCH_OUT input is asserted. Its bounded acquisition/ACK timeout is 3500 ms,
below the configured 5-second Task Watchdog deadline. The implemented SFM
contract treats `user_id=0/Q3=0x00` as `NO_MATCH`, and treats a non-zero
12-bit user ID with role `1..3` as a MATCH candidate. A candidate grants access
only after HMAC-SHA256 of its two-byte big-endian user ID matches the local NVS
allowlist; role/status alone can never unlock. Q3 `0x18` is interrupted. The
observed Q3 `0x83`, out-of-range IDs, zero-ID/non-zero-role tuples, and all
undefined combinations remain `UNVERIFIED_SEMANTICS` and are denied. The ACK
contains no verified similarity score, so none is fabricated. These decoder
rules are host-tested but still require physical post-enrollment validation on
the connected module revision.

If the bounded `0x0C` transaction times out or is malformed, the driver sends
one valid unsupported `0xFE` frame as the documented acquisition interruption
procedure and receives its bounded response. UART is not deleted while image
acquisition may be active. The fingerprint task then runs the same bounded
`0xFE`/`0xFD` synchronization and `0x09` probe on the installed UART.

TOUCH_OUT is handled by the explicit state machine
`OFFLINE -> READY -> TOUCH_DETECTED -> COMMAND_IN_PROGRESS ->
WAIT_FINGER_RELEASE`, with `RECOVERING` used after lost synchronization. Assert
and release are debounced for 50 ms and 75 ms respectively. A high level during
`COMMAND_IN_PROGRESS` cannot start another command, and a stable low release is
required before rearming.

`CONFIG_ACCESS_TZM1026_HEX_LOG` enables bounded TX/RX hex logs (at most 32
received bytes) and defaults off. Enable it only for a bounded hardware capture.

## Fingerprint enrollment maintenance

The external active-high GPIO5 button is sampled by the fingerprint owner.
Press is debounced for 50 ms, a continuous 3000 ms hold emits exactly one
request, and a stable 75 ms release is required before rearming. A button held
at boot cannot trigger until it has first been released. GPIO0 remains dedicated
to the existing RFID enrollment action.

Maintenance first acquires the access-mode mutex and forces the relay OFF. It
then requires READY, bounded FE/FD resynchronization, a valid `0x09` user count,
and a valid `0x0D` non-zero unused user ID before command `0x01` can be sent.
The 3C3R sequence is `0x01` with big-endian ID and role 1, then `0x02`, then
`0x03`. Every stage has a bounded 3500 ms ACK wait; PLACE/REMOVE waits are
bounded, debounced through TOUCH_OUT, and feed the Task Watchdog. A stable
release is required between stages. Undefined statuses fail closed, and any
failed sequence sends one verified FE interruption and requires recovery.

Only after the module reports final enrollment success does the firmware store
HMAC-SHA256 of the two-byte big-endian user ID. It commits the hash before
`fp_count`, re-queries `0x09`, and succeeds only if the module count increased.
If NVS storage or count verification fails, it displays ROLLBACK, attempts
module command `0x04`, and removes the local hash. The delete ACK's user-ID echo
semantics are not proven; its current verified contract is matching command,
reserved byte zero, valid XOR, and success status. I am not sure whether this
module revision echoes the deleted ID, so rollback stays fail-closed and
physical deletion evidence is mandatory.

OLED maintenance screens are passed through a one-element overwrite queue to
`access_ui`; the fingerprint task never touches I2C. The relay is forced OFF on
entry and every exit. A full success displays SUCCESS for three seconds and
restarts the node; failures return to bounded recovery/READY without an
automatic retry.

## Failure isolation and recovery

- RC522: GPIO14 hardware reset plus soft reset, version-register detection,
  25 ms transceive deadlines, protocol/BCC/CRC checks, and reinitialization
  after three communication failures.
- TZM1026: UART1 at the confirmed 115200 8N1 mapping, fixed eight-byte SFM
  commands, bounded `0xF5` resynchronization, strict checksum/command validation,
  bounded `0xFE`/`0xFD` startup synchronization before the `0x09` probe,
  touch-gated `0x0C` recognition, RX-only stale-buffer clearing, and recovery
  on the already-installed UART. A timeout or malformed ACK changes only
  fingerprint readiness; RFID, OLED, relay, BLE, and network tasks continue
  independently.
- OLED: optional, address-probed, bus-reset/retry behavior; display errors never
  affect authorization or relay state.
- Relay: validated active level/release delay, centralized writer, idempotent
  held/release/force-OFF commands, queue overflow recovery, OFF on invalid
  commands and controlled restart.
- Wi-Fi/gateway: disconnect callbacks only schedule an ESP timer; they never
  sleep. Reconnect backoff caps at 60 seconds. HTTP can block only the uploader.
- BLE Mesh: starts in a low-priority supervisor after all local tasks; five
  startup attempts use exponential backoff. It honors Mesh state restored from
  the stack's own NVS records and first enables PB-ADV plus PB-GATT. If the
  controller rejects the PB-ADV scan, the next bounded attempt falls back to
  PB-GATT so an advertising-bearer failure cannot block the supervisor. Link
  callbacks are asynchronous. A successful enable callback is logged as
  stack readiness, not proof that an external provisioner received an
  advertisement. Gateway absence does not reboot the node. A restart occurs
  only after valid provisioning data is saved and the response has been given
  time to transmit.

No single peripheral initialization failure returns from `app_main` or stops
the other owner tasks.

## PlatformIO upload-offset guard

The installed `espressif32` platform's custom-partition size hook incorrectly
changes the app upload address when an OTA table is present. ESP-IDF's generated
partition binary and `flasher_args.json` correctly identify the boot-default
factory offset. `scripts/fix_espidf_upload_offset.py` restores that generated
offset immediately before PlatformIO invokes esptool and aborts if the metadata
is absent or malformed. Always confirm the upload log says
`Using ESP-IDF factory app upload offset 0x20000` for the current table.

Use only this stable device path for this node:

```sh
pio run -e esp32-s3-devkitc-1 -t upload \
  --upload-port /dev/serial/by-id/usb-1a86_USB_Single_Serial_5B8E060942-if00
pio device monitor \
  --port /dev/serial/by-id/usb-1a86_USB_Single_Serial_5B8E060942-if00 \
  --baud 115200 --dtr 0 --rts 0
```

`platformio.ini` pins the same DTR/RTS states. Do not monitor this node with
the default DTR state: on this USB auto-reset circuit it can hold BOOT/GPIO0
low and falsely enter the deliberate RFID enrollment action.

Static tests and a successful build do not prove fingerprint communication.
The module may be described as detected only after the serial capture contains
one complete eight-byte `0xF5` ACK with valid XOR and matching command. Until
that capture exists, report the precise runtime classification instead.

The 2026-07-19 bounded captures are recorded in
[`TM1026M_SERIAL_EVIDENCE.md`](TM1026M_SERIAL_EVIDENCE.md). They physically
prove the fixed-frame `0xFE` response, both TOUCH_OUT levels, the narrowly
compatible exact `0xFD/Q3=0x00` response, a valid `0x09` ACK with user count
zero, and touch-gated `0x0C` transport. The current enrollment, deletion,
allowlisting, rollback, and recognition paths are implemented and host-tested,
but they are not physically proven. Completion requires real `0x0D` and all
three enrollment ACKs, increased count, post-reboot enrolled-finger MATCH,
different-finger denial, and deletion/rollback captures. Q3 `0x83` remains
undefined and denied.
