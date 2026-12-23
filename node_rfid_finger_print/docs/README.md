# ESP32-S3 RFID + fingerprint access node

This PlatformIO/ESP-IDF firmware implements local-first access control with an
MFRC522 reader, TZM1026 fingerprint module, I2C status OLED, and a relay-module
input. Local credential processing and relay control do not depend on BLE,
Wi-Fi, the gateway, or event-upload success. Missing peripherals are isolated
and retried with capped exponential backoff.

The authoritative wiring, electrical constraints, task/core plan, recovery
behavior, and verification boundary are documented in
[`HARDWARE_RUNTIME.md`](HARDWARE_RUNTIME.md). Credential-store provisioning is
documented in [`CREDENTIAL_STORE.md`](CREDENTIAL_STORE.md). The bounded
TM1026M hardware capture is recorded in
[`TM1026M_SERIAL_EVIDENCE.md`](TM1026M_SERIAL_EVIDENCE.md).

## Bench status (last verified on hardware: 2026-08-26)

- **MFRC522** `detected version=0x92`, **TZM1026** handshake valid with
  `user_count=4`, **SSD1306** at I²C `0x3C` renders the pairing QR, and
  `PAIRING_FSM: Pairing started for NODE-ACCESS-01 (120s window)`.
- **MPR121 keypad absent** (`ESP_ERR_TIMEOUT` at `0x5A`); the node falls back to
  `Virtual Keypad enabled`, so there is no physical `*010#` trigger or PIN entry.
- **BLE Mesh pairing discovery** works only with `CONFIG_BLE_MESH_PB_GATT=y`. Until
  2026-08-26 this node shipped with PB-GATT off, so it advertised nothing but the
  PB-ADV Unprovisioned Device Beacon (AD type `0x2B`), which carries no service UUID —
  the AOSP gateway's PB-GATT-only provisioner could never match it, and the 120 s
  pairing window always expired unseen. The node now advertises the Mesh Provisioning
  Service `0x1827` with its real 16-byte device UUID in the service data, and the
  gateway logs `Found BLE node: NODE-ACCESS-01 [E8:F6:0A:xx:xx:xx]`. A `#error` guard in
  `src/ble_mesh_handler.c` fails the build if PB-GATT is ever turned back off, because
  `esp_ble_mesh_node_prov_enable()` silently masks unsupported bearers and still
  returns `ESP_OK`.
- Board identity: USB serial `usb-1a86_USB_Single_Serial_<ACCESS_USB_SERIAL>`. Confirm it by the
  I²C bus scan (`answered: 0x3C`) before flashing — the two DevKitC-1 boards do **not**
  enumerate as `/dev/ttyACM*` in a stable order.

Build and host-test commands:

```sh
pio run -e esp32-s3-devkitc-1
cmake -S test -B /tmp/node-rfid-access-tests
cmake --build /tmp/node-rfid-access-tests
ctest --test-dir /tmp/node-rfid-access-tests --output-on-failure
```

Flash and monitor the connected ESP32-S3 DevKitC-1:

```sh
pio run -e esp32-s3-devkitc-1 -t upload \
  --upload-port /dev/serial/by-id/usb-1a86_USB_Single_Serial_<ACCESS_USB_SERIAL>-if00
pio device monitor \
  --port /dev/serial/by-id/usb-1a86_USB_Single_Serial_<ACCESS_USB_SERIAL>-if00 \
  --baud 115200 --dtr 0 --rts 0
```

The DTR/RTS settings are also pinned in `platformio.ini`. In particular, an
asserted DTR line can pull the ESP32-S3 BOOT/GPIO0 maintenance input low and
must not be allowed to open an enrollment window accidentally.
