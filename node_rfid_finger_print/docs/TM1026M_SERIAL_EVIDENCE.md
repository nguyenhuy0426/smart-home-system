# TM1026M physical serial evidence

Capture date: 2026-07-19 (Asia/Ho_Chi_Minh)

Device path:

```text
/dev/serial/by-id/usb-1a86_USB_Single_Serial_<ACCESS_USB_SERIAL>-if00
```

The diagnostic build had `CONFIG_ACCESS_TZM1026_HEX_LOG=y`. PlatformIO flashed
successfully and the upload hook reported:

```text
Using ESP-IDF factory app upload offset 0x20000
```

The serial monitor ran at 115200 baud. The firmware reported UART1, 8 data
bits, no parity, 1 stop bit, no flow control, ESP TX GPIO16, ESP RX GPIO15, and
TOUCH_OUT GPIO17.

## Fast-handshake capture

The first bounded attempt required 12 `0xFE` transmissions before a valid ACK.
Later retries received it on attempt 2. The transmitted frame was:

```text
FE TX: F5 FE 00 00 00 00 FE F5
```

The physical response was:

```text
FE RX: F5 FE 00 00 01 00 FF F5
```

Validation:

- start and end are `0xF5`;
- ACK command is the expected `0xFE`;
- reserved byte is `0x00`;
- `FE XOR 00 XOR 00 XOR 01 XOR 00 = FF`, matching byte 6;
- Q3 is `0x01` (`TA_FAIL`), matching the documented unsupported-command result.

After the valid `0xFE` response, `uart_get_buffered_data_len()` reported 16
stale RX bytes and `uart_flush_input()` returned `ESP_OK`. No TX buffer or
other peripheral was cleared.

The firmware then transmitted exactly one synchronization frame:

```text
FD TX: F5 FD 00 00 00 00 FD F5
```

The physical response, reproduced on three bounded retries, was:

```text
FD RX: F5 FD 00 00 00 00 FD F5
```

This response has valid framing, a matching `0xFD` command, reserved byte
`0x00`, and valid checksum (`FD XOR 00 XOR 00 XOR 00 XOR 00 = FD`). Its Q3
status is `0x00`, however, while the supplied startup procedure requires
`TA_FAIL (0x01)`. The firmware therefore classified it as
`UNEXPECTED_STATUS`, refused synchronization, and did not send the `0x09`
functional probe.

## TOUCH_OUT capture

GPIO17 was physically sampled at both levels:

```text
00:17:07.015 TOUCH_OUT level=0 active_level=1 touched=0
00:17:37.124 TOUCH_OUT level=1 active_level=1 touched=1
```

This confirms active-high touch signaling for the connected wiring. Because
the `0xFD` acceptance condition failed, the state machine remained `OFFLINE`;
no touch-gated `0x0C` command was issued.

After the bounded capture, the active sdkconfig was restored to
`CONFIG_ACCESS_TZM1026_HEX_LOG` disabled, rebuilt, and flashed again at factory
offset `0x20000`. A final monitor check showed the same valid `0xFE` validation
and `0xFD/0x00` rejection without raw-byte log lines. RFID processing continued
and the relay owner continued to report GPIO4 at its configured safe OFF level
while fingerprint retries remained isolated.

## Initial verification boundary

Physical fixed-frame UART communication and the `0xFE` handshake response are
proven. Full TM1026M synchronization, get-user-count, 1:N recognition, and
enrollment are not proven. The remaining blocker is the reproducible mismatch
between the documented `0xFD` Q3 value (`0x01`) and the connected module's Q3
value (`0x00`). That difference must be resolved against the exact module
firmware/protocol revision before changing the acceptance rule.

## 2026-07-19 compatibility capture

The follow-up build enabled only the explicit
`CONFIG_ACCESS_TZM1026_FD_Q3_ZERO_COMPAT` path. The same exact physical `0xFD`
response was accepted because its raw response was exactly eight bytes and all
framing, reserved-byte, checksum, and command checks passed:

```text
0xFD TX: F5 FD 00 00 00 00 FD F5
0xFD RX: F5 FD 00 00 00 00 FD F5
```

The driver immediately issued the functional probe. Exact physical bytes:

```text
0x09 TX: F5 09 00 00 00 00 09 F5
0x09 RX: F5 09 00 00 00 00 09 F5
```

The matching `0x09` ACK had Q1/Q2 `0x0000`, Q3 `0x00`, reserved `0x00`, and a
valid XOR. User count zero is plausible, so this capture proves the connected
module reaches READY through the bounded compatibility path.

Real-finger TOUCH_OUT assertions then gated command `0x0C`. Repeated captures
returned this complete matching frame:

```text
0x0C TX: F5 0C 00 00 00 00 0C F5
0x0C RX: F5 0C 00 00 00 00 0C F5
```

Q3 `0x00` is not one of the matching protocol's accepted MATCH, NO_USER,
acquisition-timeout, or operation-failure results in the current evidence, so
the firmware classified it as `UNDOCUMENTED_OR_INCONSISTENT_ACK` and did not
authorize it. One further real-finger acquisition produced no bytes within
3500 ms. A late matching `0x0C` frame arrived while the interrupt transaction
was already waiting for `0xFE`:

```text
late 0x0C RX: F5 0C 00 00 18 00 14 F5
```

It was correctly rejected as the wrong command for the active interrupt
transaction. No meaning is guessed for Q3 `0x18`.

The updated boundary is therefore: synchronization and `0x09` user-count are
physically proven; `0x0C` transport and touch gating are physically proven,
but no valid MATCH/NO_USER/acquisition-failure recognition result is proven.
Fingerprint enrollment, deletion, enumeration, and ESP32 fingerprint
allowlisting remain intentionally unimplemented until a successful matching
`0x0C` result and the exact enrollment protocol are both available.

## Recognition-table conflict and current fail-closed behavior

A later bounded diagnostic image re-enabled raw hex logging without changing
the recognition parameters or the fail-closed access path. The module still
reported `user_count=0`. Three separate touch/release cycles produced the
all-zero response; the first complete timed pair was:

```text
15:11:56.715 0x0C TX: F5 0C 00 00 00 00 0C F5
15:11:57.035 0x0C RX: F5 0C 00 00 00 00 0C F5
```

A different series of touch/release samples captured the intermittent Q3
`0x83` result as a complete frame:

```text
15:15:07.314 0x0C TX: F5 0C 00 00 00 00 0C F5
15:15:07.596 0x0C RX: F5 0C 00 00 83 00 8F F5
```

Both responses had valid framing, command, reserved byte, and XOR. Neither is
assigned a semantic meaning. The diagnostic run also reproduced a slow
acquisition: the original `0x0C` timed out after 3500 ms, and the interrupting
`0xFE` transaction received a late matching `0x0C` response instead:

```text
15:15:02.619 0x0C TX: F5 0C 00 00 00 00 0C F5
15:15:06.132 0x0C RX: <no bytes before timeout>
15:15:06.143 0xFE TX: F5 FE 00 00 00 00 FE F5
15:15:06.452 late 0x0C RX: F5 0C 00 00 18 00 14 F5
```

The late response was rejected as the wrong ACK for the active `0xFE`
transaction. A bounded FE/FD/09 recovery then restored READY without
reinitializing the UART driver. No relay transition or access event occurred.

The protocol sources available for review do not resolve the conflict:

- the matching TM1026M product specification describes the 115200-baud wiring,
  `0xFE`/`0xFD` fast handshake, and interrupt-driven `0x0C` workflow, but does
  not define the recognition ACK values;
- an older generic F5 command table describes `0x0C` Q3 as a privilege value
  and uses separate ACK status values such as no-user and timeout;
- a newer ADH F5-family guide for different hardware describes the all-zero
  `0x0C` tuple as identify-not-found, but does not define `0x83`.

Those sources are not interchangeable evidence for the connected module. The
firmware consequently logs every structurally valid `0x0C` tuple as
`UNVERIFIED_SEMANTICS` and blocks it from the access-control and relay paths.
No value, including `0x00`, `0x83`, or an apparent page ID/privilege tuple, is
mapped to MATCH, NO_USER, timeout, or success.

The diagnostic captures still required before implementing enrollment or
deletion are a protocol-valid no-finger transaction (the documented workflow
does not issue `0x0C` until TOUCH_OUT asserts), a successfully enrolled finger,
the same finger after reboot, and a different finger after enrollment. The
exact connected-module enrollment command, stage parameters, release
requirements, page-ID encoding, privilege values, ACK results, and rollback
behavior remain unverified.

## Collecting the captures (retained diagnostic log, 2026-08-28)

The four missing captures listed above cannot be gathered from a live console
alone: the interesting failures happen hours or days apart, and the session
that shows a previously-enrolled finger being rejected is usually one where
nobody is watching the terminal. The firmware therefore retains every TZM1026
transaction in a bounded ring that survives power loss.

Build settings (already set in `sdkconfig.esp32-s3-devkitc-1`):

```text
CONFIG_ACCESS_FP_DIAG_LOG=y
CONFIG_ACCESS_TZM1026_HEX_LOG=y
```

What is recorded, per transaction: the command byte, the receive outcome, the
ACK's Q1/Q2/Q3, the first eight raw bytes actually received, the transaction
duration, the TOUCH_OUT level, the retry index within the touch, and the
verdict the driver decoded. Nothing else. No credential hash, PIN, or card UID
is stored, and the log cannot influence an authorization decision — it is
written after `execute_command()` has already returned its result.

Capacity is 64 records (roughly 20-60 finger touches). The ring overwrites the
oldest record when full, and is written to NVS at the end of every touch, in
its own `fp_diag` namespace. If flash ever refuses the write, persistence
disables itself for the rest of the boot and the blob is erased, so
diagnostics can never displace credential or PIN storage.

### Procedure

1. Flash and test normally. Include the case that matters: enroll a finger,
   confirm it works, then come back the next day and try the same finger.
2. Power-cycle, or press `*008#` on the keypad.
3. Read the console. Every retained record prints between the dump markers.

At boot the dump happens before any command runs, so a session that ended with
the power being pulled is still fully readable.

```text
I FP_DIAG: ==== FPDIAG DUMP begin records=17 capacity=64 boot_id=4 ====
I FP_DIAG: FPDIAG seq=41 boot=3 t=124902 try=1 cmd=0x0C touch=1 dur=291 rx=VALID_ACK scan=MATCH Q=00/07/01 uid=7 raw=F50C000701000AF5
I FP_DIAG: FPDIAG seq=42 boot=3 t=125430 try=1 cmd=0x0C touch=1 dur=318 rx=VALID_ACK scan=UNVERIFIED Q=00/00/83 uid=0 raw=F50C000083008FF5
I FP_DIAG: ==== FPDIAG DUMP end ====
```

Field meanings: `seq` is monotonic across reboots and `boot` increments once
per power-on, so the two together order the whole history and mark where each
session began. `try` is the retry index inside one finger touch. `dur` is TX
start to ACK or timeout. `rx` is the framing outcome; `scan` is the verdict
the driver returned to the access path.

### The questions this is meant to answer

- **What does `Q3=0x83` actually mean on this module revision?** Compare the
  `scan=UNVERIFIED Q=00/00/83` records against what the operator observed at
  that moment. If `0x83` consistently appears on presentations of an enrolled
  finger and never on an unenrolled one, that is the first real evidence for a
  mapping. It stays denied until then.
- **Is the reported failure a NO_MATCH or a blocked UNVERIFIED?** These look
  identical to the operator and have completely different fixes.
- **Does the module answer at all?** `rx=NO_BYTES dur=3500` means the
  recognition timed out, not that the finger was rejected.
- **Does retrying help?** `try=2` or `try=3` records ending in MATCH show
  false rejects that the retry loop is now absorbing; if the retries all come
  back NO_MATCH, the template itself is the problem.
- **Does the module reject a repeat enrollment of an already-enrolled
  finger?** The `0x01` stage records show the ACK, which decides whether the
  same finger can be enrolled under several user IDs.

Turn `CONFIG_ACCESS_FP_DIAG_LOG` off before deployment once the captures are
in hand. Doing so compiles the ring out entirely; it does not need the NVS
blob to be erased, but `nvs_erase_key` on the `fp_diag` namespace will drop it.
