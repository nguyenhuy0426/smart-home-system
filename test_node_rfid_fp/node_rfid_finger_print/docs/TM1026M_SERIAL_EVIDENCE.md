# TM1026M physical serial evidence

Capture date: 2026-07-19 (Asia/Ho_Chi_Minh)

Device path:

```text
/dev/serial/by-id/usb-1a86_USB_Single_Serial_5B8E060942-if00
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

## Integrated enrollment implementation boundary

The firmware now contains a GPIO5-triggered, bounded 3C3R implementation based
on the operator-supplied BIOSEC/SFM command table: `0x0D` unused ID,
`0x01/0x02/0x03` enrollment, `0x04` delete, `0x09` count, and `0x0C`
recognition. Every frame still requires exact markers, reserved byte zero, XOR,
and matching command. Undefined tuples, including the physically observed
Q3 `0x83`, remain denied.

The implementation adds only host-tested protocol/maintenance logic; it does
not retroactively prove the connected module's enrollment or recognition
semantics. Physical acceptance still requires timestamped raw frames for:

1. valid `0x0D` non-zero unused user ID;
2. successful ACKs for all three enrollment stages with required releases;
3. `0x09` count increase;
4. the enrolled finger matching after restart and passing the NVS HMAC allowlist;
5. a different finger producing denial;
6. delete/rollback followed by count reduction and denial of the removed finger.

The current delete ACK validation proves command `0x04`, structural validity,
and success status. I am not sure whether this exact module revision echoes the
deleted user ID in Q1/Q2; the code does not claim that it does, and rollback
remains fail-closed until physical evidence resolves it.
