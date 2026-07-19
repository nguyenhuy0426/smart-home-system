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
  --upload-port /dev/serial/by-id/usb-1a86_USB_Single_Serial_5B8E060942-if00
pio device monitor \
  --port /dev/serial/by-id/usb-1a86_USB_Single_Serial_5B8E060942-if00 \
  --baud 115200 --dtr 0 --rts 0
```

The DTR/RTS settings are also pinned in `platformio.ini`. In particular, an
asserted DTR line can pull the ESP32-S3 BOOT/GPIO0 maintenance input low and
must not be allowed to open an enrollment window accidentally.
