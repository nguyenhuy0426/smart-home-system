# Fingerprint integration validation report

## Implemented

- Active-high GPIO5 button FSM: 50 ms press debounce, 3000 ms continuous hold,
  one request while held, 75 ms release rearm, no internal pulls.
- Bounded TZM1026 `0x09`, `0x0D`, `0x01/0x02/0x03`, `0x04`, and verified
  `0x0C` decoding paths without changing UART pins or startup handshake.
- GPIO5 maintenance orchestration in the fingerprint owner task.
- OLED state transfer to the sole I2C owner through a one-element overwrite
  queue.
- Relay fail-OFF exclusion against concurrent RFID/fingerprint grants.
- Fingerprint HMAC allowlist enrollment/deletion under a credential-store mutex.
- Power-loss-recoverable local fingerprint deletion transaction.
- Rollback when NVS persistence or post-enrollment user-count verification
  fails.

## Validation performed in the review environment

- `access_security_tests`: passed.
- `rfid_session_tests`: passed.
- `fingerprint_maintenance_tests`: passed.
- Edited ESP-IDF integration units passed C11 syntax checks with
  `-Wall -Wextra -Werror` against local API stubs.
- Static audit found no application `malloc/calloc/realloc/free`, no new
  hardcoded secrets, no duplicate GPIO ownership, and no new GPIO4 writer.

A real PlatformIO/ESP-IDF link and flash were not possible in the review
container because the ESP-IDF framework and Xtensa toolchain referenced by the
uploaded machine-specific environment were not installed. Build and hardware
validation must be run on the target development host.

## Physical acceptance still required

- valid `0x0D` unused-ID response;
- all three enrollment ACKs and TOUCH_OUT release boundaries;
- `0x09` count increase;
- post-reboot enrolled-finger grant;
- different-finger denial;
- delete/rollback and removed-finger denial;
- confirmation that Q3 `0x83` remains denied.

I am not sure whether this TM1026M revision echoes the deleted user ID in the
`0x04` ACK. The implementation validates framing, XOR, command, reserved byte,
and success status only, and keeps rollback fail-closed.
