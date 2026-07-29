# ESP32-S3 RFID + fingerprint access node

Local-first ESP-IDF firmware for MFRC522 RFID, BIOSEC TM1026M fingerprint,
SSD1306 OLED, and a relay-module input. Authorization and relay control do not
depend on BLE, Wi-Fi, the gateway, or audit upload success. Peripheral failures
are isolated with bounded retry/recovery and fail-OFF behavior.

See [`HARDWARE_RUNTIME.md`](HARDWARE_RUNTIME.md),
[`CREDENTIAL_STORE.md`](CREDENTIAL_STORE.md), and
[`TM1026M_SERIAL_EVIDENCE.md`](TM1026M_SERIAL_EVIDENCE.md).

## Build and tests

```sh
cmake -S test -B /tmp/node-rfid-access-tests -DCMAKE_BUILD_TYPE=Release
cmake --build /tmp/node-rfid-access-tests
ctest --test-dir /tmp/node-rfid-access-tests --output-on-failure
~/.platformio/penv/bin/pio run -e esp32-s3-devkitc-1
```

## Flash and monitor

Verify `/dev/ttyACM0` is this ESP32-S3 before using it:

```sh
~/.platformio/penv/bin/pio run -e esp32-s3-devkitc-1 \
  -t upload --upload-port /dev/ttyACM0
~/.platformio/penv/bin/pio device monitor \
  --port /dev/ttyACM0 --baud 115200 --dtr 0 --rts 0 --filter time
```

The upload log must say `Using ESP-IDF factory app upload offset 0x20000`.
DTR/RTS are pinned because the default monitor state can pull BOOT/GPIO0 low.
Use the stable `/dev/serial/by-id/...` path instead when available.

## Manual fingerprint enrollment

Wire the verified active-high module button `VCC→3V3`, `GND→GND`, `SIG→GPIO5`.
Boot normally, wait for TZM1026 READY and a loaded credential store, then hold
GPIO5 for three seconds and release it. Follow OLED prompts `PLACE 1/3`,
`REMOVE`, `PLACE 2/3`, `REMOVE`, `PLACE 3/3`. On full module ACK, NVS commit,
and increased `0x09` count, SUCCESS is displayed for three seconds and the node
restarts. Then test the enrolled finger and a different finger.

This source implements and host-tests the flow, but physical completion is not
claimed until real three-stage ACKs, count increase, post-reboot match,
different-finger denial, and deletion/rollback evidence are captured. Q3
`0x83` remains undefined and denied.
