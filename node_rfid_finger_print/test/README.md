# Access-node host safety tests

These tests exercise authorization and protocol validation without actuating GPIO or requiring
RFID/fingerprint hardware.

```sh
cmake -S test -B /tmp/access-node-tests
cmake --build /tmp/access-node-tests
ctest --test-dir /tmp/access-node-tests --output-on-failure
```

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

The firmware build additionally compiles the authoritative `board_pins.h`
static assertions, so duplicate GPIO ownership, invalid output-capable pins, or
an invalid relay active level fails before flashing. Host tests never actuate
GPIO and are not evidence of relay polarity, OLED controller identity, or
physical peripheral operation.
