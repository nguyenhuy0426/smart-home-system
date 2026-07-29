# Fingerprint enrollment implementation

GPIO5 is an externally driven active-high maintenance input: 0 V released and
approximately 3.3 V pressed, with both ESP32 internal pulls disabled. The pure
button FSM requires 50 ms stable press, 3000 ms continuous hold, emits once,
and rearms only after 75 ms stable release.

The fingerprint task owns GPIO5, TOUCH_OUT, and UART1. The access UI task remains
the sole OLED/I2C owner; a one-element overwrite queue transfers only the latest
maintenance state. An access-mode mutex blocks all RFID/fingerprint grants
while maintenance owns the module, and the relay owner receives FORCE_OFF on
entry and every exit.

Enrollment gate:

```text
READY -> FE/FD resync -> 0x09 count -> 0x0D unused ID
```

Only a valid non-zero ID allows the three bounded stages:

```text
0x01(ID_H, ID_L, role=1) -> release -> 0x02 -> release -> 0x03
```

After final success, the ESP32 stores only HMAC-SHA256 of the two-byte
big-endian ID, commits it before `fp_count`, and requires a fresh `0x09` count
to increase. Failure triggers module delete plus local-hash rollback. A durable
NVS deletion marker lets boot safely complete interrupted local deletion; an
invalid transaction keeps authorization locked.

Host tests cover button timing, frame construction/decoding, stage order,
required release, timeout/error mapping, maintenance gating, NVS callback
success/rollback behavior, zero-ID NO_MATCH, non-zero ID/role MATCH candidate,
and undefined `0x83` denial. Hardware acceptance is still pending.
