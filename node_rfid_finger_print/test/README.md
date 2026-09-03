# Access-node host safety tests

These tests exercise authorization and protocol validation without actuating GPIO or requiring
RFID/fingerprint hardware.

```sh
# Run from node_rfid_finger_print/. Always start from a clean build dir: a stale
# CMake cache from a different source path silently rebuilds nothing.
rm -rf /tmp/access-node-tests
cmake -S test -B /tmp/access-node-tests
cmake --build /tmp/access-node-tests -j8
ctest --test-dir /tmp/access-node-tests --output-on-failure
```

Current status: **17/17 passing**.

| # | Suite | What it pins down |
|---|-------|-------------------|
| 1 | `access_security_tests` | authorization decisions, fail-closed defaults |
| 2 | `rfid_session_tests` | card session lifecycle, debounce, removal timing |
| 3 | `fingerprint_maintenance_tests` | TZM1026 enrollment/maintenance state |
| 4 | `keypad_pin_tests` | PBKDF2 PIN verifiers, per-slot salts, lockout |
| 5 | `command_dedupe_tests` | idempotent relay commands, replay suppression |
| 6 | `prov_seal_tests` | HKDF-SHA256 + AES-256-GCM sealed config, AAD binding, QR node-id and SSID length boundaries |
| 7 | `mesh_opcode_tests` | vendor opcode encode/decode, non-`0x02` payload rejection |
| 8 | `mesh_address_tests` | unicast/group address validation |
| 9 | `mesh_prov_state_tests` | provisioning state machine transitions |
| 10 | `pairing_flow_tests` | 120 s window, OOB zeroization, **fail-closed QR abort** |
| 11 | `http_auth_tests` | HMAC-SHA256 timestamp/nonce ingest auth |
| 12 | `credential_json_tests` | bounded JSON parsing of credential payloads |
| 13 | `qr_render_tests` | `SH1:` text → QR matrix rendering |
| 14 | `qr_decode_roundtrip` | Base32 OOB encode → decode round trip |
| 15 | `qr_stack_budget` | QR encoder stays inside the task stack budget |
| 16 | `fp_id_alloc_tests` | Fingerprint page-ID bitmap allocator: NVS-persisted 4096-bit map, seeding from the module user count, mark-before-enroll, and release on rollback or delete |
| 17 | `fp_diag_log_tests` | Fingerprint diagnostic ring order, dirty tracking, byte-exact NVS wire format, and line rendering |

Covered cases: unknown card, valid allowlisted credential, missing hardware,
authorized and denied physical-card sessions, duplicate UID suppression,
transient `NO_CARD` and communication errors, exact 499/500 ms removal timing,
5000 ms post-removal hold, debounce cancellation, abnormal UID replacement,
enrollment isolation until removal, queue-overflow fail-OFF, bounded reader
recovery, invalid UIDs, long uptime, idempotent relay commands, and exactly one
access outcome and relay transition per normal physical presentation,
valid fixed eight-byte SFM/TZM1026 `0xF5` frames, checksum errors, start/end and
reserved-byte framing errors, ACK-command mismatches, truncated frames,
leading-noise and false-start resynchronization, multiple queued responses,
valid `0xFE` fast-handshake and `0xFD` synchronization responses, rejection of
the obsolete `EF01` format, and MFRC522 UID BCC/CRC validation.

`pairing_flow_tests` additionally pins the fail-closed pairing contract: when
`display_qr` returns false (no OLED on the bus, I2C failure, encoder overflow)
`pairing_fsm_start()` must return false, must NOT call `enable_beacon`, must
zeroize the Static OOB, and must land back in `PAIRING_STATE_IDLE`. Regressing
that check reintroduces a node advertising a 120 s provisioning beacon whose
secret no operator can read.

`board_pins.h` is the authoritative pin map, but it carries **no**
`_Static_assert` guards: duplicate GPIO ownership, a non-output-capable pin, or
an invalid relay active level will compile and flash without complaint. The only
board-level guards are the two Python checks in `test/`
(`qr_decode_check.py`, `stack_budget_check.py`), neither of which inspects pins.
Review pin edits by hand. Host tests never actuate GPIO and are not evidence of
relay polarity, OLED controller identity, or physical peripheral operation.
