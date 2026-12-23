# Bring-up notes

Bench results of 2026-08-26 and the faults found while bringing up the nodes and the gateway, written at that time.
The [main README](../README.md) describes the current state. Pin assignments changed later (for example MQ-7 moved from
GPIO2 to GPIO20): the source of truth is `include/board_pins.h` of each node.

MAC addresses, USB serial numbers and LAN addresses are masked.

## 🧪 Bench Bring-Up Status (last verified on hardware: 2026-08-26)

Both nodes build, flash, pass their host tests, and **render a scannable pairing QR**.
This table records what the boards reported on their own serial console after the
latest flash, not what the schematic intends.

> ⚠️ **Identify the board before you flash it.** The two DevKitC-1 boards enumerate as
> `/dev/ttyACM0` and `/dev/ttyACM1` in whatever order the kernel probes them, and the
> order is *not* stable across reboots or re-plugs. Flashing them backwards is silent —
> both images boot fine, they just find no peripherals. Use the stable USB serial number
> (`ls -l /dev/serial/by-id/`) and confirm against the I²C bus scan in the boot log:
>
> | Board | USB serial (this bench) | Fingerprint in the boot log |
> |-------|-------------------------|------------------------------|
> | **ACCESS** (`node_rfid_finger_print`) | `usb-1a86_USB_Single_Serial_<ACCESS_USB_SERIAL>` | `ACCESS_I2C: bus scan: … answered: 0x3C` + `MFRC522: detected version=0x92` |
> | **ENV** (`smarthome_node_sensor`) | `usb-1a86_USB_Single_Serial_<ENV_USB_SERIAL>` | `BME680_I2C: BME680 detected address=0x77 chip_id=0x61` |
>
> Note the ST7789 is SPI with no read-back, so `DISPLAY_ST7789: ST7789 240x240 ready`
> prints even on a board with no panel attached. It is **not** evidence of correct
> flashing; the I²C scan is.

### Firmware & software

| Item | Status | Evidence |
|------|--------|----------|
| ACCESS host tests | ✅ 15/15 | `ctest --test-dir … --output-on-failure` |
| ENV host tests | ✅ 9/9 | same |
| Gateway JVM unit tests | ✅ 103/103 | `m SmartHomeSystemUnitTests` then `java -cp … org.junit.runner.JUnitCore …` — see *Gateway unit tests* below |
| ACCESS firmware | ✅ builds & flashes | RAM 23.4 %, Flash 85.9 %, `Wrote 1801312 bytes … at 0x00020000`, `Hash of data verified.` |
| ENV firmware | ✅ builds & flashes | RAM 22.7 %, Flash 82.5 %, `Wrote 1731136 bytes … at 0x00020000`, `Hash of data verified.` |
| **ACCESS QR pairing** | ✅ **working** | `SSD1306: SSD1306 0.96" OLED initialized at I2C address 0x3C (128x64)` → `BLE_MESH_HANDLER: Pairing QR rendered on display` → `PAIRING_FSM: Pairing started for NODE-ACCESS-01 (120s window)` |
| **ENV QR pairing** | ✅ **working** | `DISPLAY_ST7789: ST7789 240x240 ready` → `Pairing QR rendered on display` → `PAIRING_FSM: Pairing started for NODE-ENV-01 (120s window)` |
| ENV BLE Mesh + time sync | ✅ | `BLE[ready=yes] TIME[synced=yes]`, heap ≈ 188 KB free, cycle ≈ 84 ms |
| **Gateway discovers both nodes** | ✅ **working** (needs `CONFIG_BLE_MESH_PB_GATT=y`) | `BleMeshService: Found BLE node: NODE-ENV-01 [3C:0F:02:xx:xx:xx]` / `NODE-ACCESS-01 [E8:F6:0A:xx:xx:xx]` — see *Pairing discovery* below |
| AOSP `SmartHomeSystem` | ✅ builds | `#### build completed successfully ####`, `SmartHomeSystem.apk` 60.8 MB in `out/target/product/rpi4/system/priv-app/` |

### Peripherals — as reported by the boards

| Peripheral | Bus / pins | Status | Notes |
|------------|-----------|--------|-------|
| **SSD1306 OLED** | ACCESS, I²C `0x3C` | ✅ detected | 128×64, renders the pairing QR at scale 2. |
| **MFRC522 RFID** | ACCESS, SPI2 CS=10 MOSI=11 SCK=12 MISO=13 RST=14 | ✅ `detected version=0x92` | 43 dB gain. |
| **TZM1026 fingerprint** | ACCESS, UART1 TX=16 RX=15 @115200, TOUCH=17 | ✅ detected | Handshake `0xFE` valid, `user_count=4` already enrolled. |
| **BME680** | ENV, I²C `0x77` | ✅ detected, `chip_id=0x61` | T and RH valid (≈32 °C / 72 %), gas resistance valid (≈1.1–1.4 MΩ). **Pressure reads a rock-steady ≈1754 hPa**, which is outside the datasheet's 300–1100 hPa range, so it is now gated to `nan` rather than published (see below). Suspect a clone or miscalibrated module — not fixable in software. |
| **MPR121 keypad** | ACCESS, I²C `0x5A` | ⚠️ absent (`ESP_ERR_TIMEOUT`) | Node falls back to `Virtual Keypad enabled`; no physical `*010#` trigger or PIN entry. |
| **MQ-7 CO** | ENV, GPIO2 / ADC1_CH1 | ⚠️ uncalibrated | `MQ7[calibration_missing … CO=nanppm]`; raw ADC is healthy (≈470 counts / 414 mV). Needs the 600 s calibration run before any CO value is published. |
| **GP2Y1014AU0F dust** | ENV, LED GPIO4 / Vo GPIO5 / ADC1_CH4 | ⚠️ safety-gated | `DUST[safety_verified=0 UNCALIBRATED status=direct_disarmed]` — intentionally fail-closed: `BOARD_GP2Y1010_ADC_SAFETY_VERIFIED` stays `0` until the 5 V Vo swing is measured and a divider proven. Not a bug. |

### Pairing discovery — fixed 2026-08-26

Until this date the gateway **could never see either node**, so QR pairing could not
start no matter how good the QR render was. Both `sdkconfig.defaults` carried
`# CONFIG_BLE_MESH_PB_GATT is not set`, so the nodes only ran the PB-ADV bearer and
only emitted the *Unprovisioned Device Beacon* (AD type `0x2B`). That beacon carries
no 16-bit service UUID. The AOSP gateway provisions through the Nordic Android Mesh
SDK, which is **PB-GATT/Proxy only** — `BleMeshService.startScanning()` filters on the
Mesh Provisioning Service `0x1827` and the Mesh Proxy Service `0x1828`, and
`NordicMeshController.acceptScanResult()` reads the node's 16-byte device UUID out of
the `0x1827` *service data*. A PB-ADV-only node can never match either filter.

The failure was completely silent on both sides:

* the firmware logged `enabling provisioning bearers PB-ADV=1 PB-GATT=1` and
  `provisioning enable complete error=0 ready=1`, because
  `esp_ble_mesh_node_prov_enable()` masks off bearers the build does not support and
  still returns `ESP_OK`;
* the gateway logged `Started BLE Mesh scanning for unprovisioned nodes` and then
  nothing, with `dumpsys bluetooth_manager` showing `Total number of results: 0` after
  464 s of `SCAN_MODE_LOW_LATENCY` scanning.

Fix: `CONFIG_BLE_MESH_PB_GATT=y` on both nodes, plus a `#error` guard in each
`ble_mesh_handler.c` so a future config change cannot silently reintroduce a node that
can never be paired. Verified after re-flash:

```
# host BLE scan — both nodes now advertise 0x1827 with their real device UUID
('3C:0F:02:xx:xx:xx', 'NODE-ENV-01',    -46, ['00001827-…'], {'00001827-…': 'dddd00000000000000003c0f02xxxxxx0000'})
('E8:F6:0A:xx:xx:xx', 'NODE-ACCESS-01', -58, ['00001827-…'], {'00001827-…': 'dddd0000000000000000e8f60axxxxxx0000'})

# gateway logcat — both nodes discovered
I BleMeshService: Found BLE node: NODE-ENV-01 [3C:0F:02:xx:xx:xx] (rssi: -41 dBm, proxy: false)
I BleMeshService: Found BLE node: NODE-ACCESS-01 [E8:F6:0A:xx:xx:xx] (rssi: -31 dBm, proxy: false)
I BleMeshService: Mesh candidate address=3C:0F:02:xx:xx:xx proxy=false
```

> ⚠️ **The manifest must keep `neverForLocation` on `BLUETOOTH_SCAN`.** Without that flag
> the platform treats every BLE scan as location-deriving, so whenever the device's
> location toggle is off (`settings get secure location_mode` == 0) it silently drops
> every scan result — no exception, no `onScanFailed`, just `Total number of results: 0`
> in `dumpsys bluetooth_manager`, and pairing can never start with nothing in the log to
> say why. The flag is now declared (fixed 2026-08-26) and both `ACCESS_FINE_LOCATION`
> and `ACCESS_COARSE_LOCATION` were dropped with it: the app calls no location API
> anywhere, so the disavowal is accurate and discovery no longer depends on the
> location toggle. Verify it survives any manifest edit with:
>
> ```bash
> aapt2 dump permissions .../SmartHomeSystem.apk | grep BLUETOOTH_SCAN
> # uses-permission: name='android.permission.BLUETOOTH_SCAN' usesPermissionFlags='neverForLocation'
> ```
>
> Reporting is sparse (first hit 8–60 s after the scan starts) because the Pi 4's BLE and
> Wi-Fi share one radio. The node's pairing window is 120 s, which is enough, but do not
> expect an instant hit.

**Net answer to "can it generate a QR and is data being transmitted?"** — Yes on the QR:
both nodes render a scannable `SH1:` code and open a 120 s pairing window. Since the
PB-GATT fix the gateway also **discovers both nodes**, so the QR can now actually be
acted on; before it, the pairing window always expired unseen. Telemetry transport is up
(BLE Mesh ready, SNTP synced, ~84 ms/cycle); the ENV node publishes real temperature,
humidity and gas resistance. Pressure, CO and dust still carry `nan` — the first because
the module is out of spec, the other two because they are deliberately withheld until
calibrated. End-to-end vendor-model telemetry still requires completing a provisioning
run from the tablet camera.

### 32-character SSID rejected by the ACCESS node — fixed 2026-08-26

The same failure shape as the QR cliff below, on the other side of the pairing
handshake, and this one was reachable with no unusual configuration at all.

`provisioning_parser.c` is byte-identical on both nodes. Its `parse_field()`
refuses a field whose length is `>= destination_size`, because the destination
must also hold the NUL:

```c
if (length < minimum_length || length >= destination_size || ...) return false;
```

The destination sizes come from `app_config_t` in each node's `nvs_config.h`,
and the two nodes disagreed:

| | `wifi_ssid` | longest SSID accepted |
|---|---|---|
| `node_sensor_enviroment` | `char wifi_ssid[33]` | 32 — correct |
| `node_rfid_finger_print` | `char wifi_ssid[32]` | **31** |

IEEE 802.11-2020 §7.3.2.1 makes an SSID up to **32 octets**. So a home whose
Wi-Fi name is exactly 32 characters long — legal, and not rare among ISP-default
SSIDs — could pair `NODE-ENV-01` off its QR and would watch `NODE-ACCESS-01`
fail every time. The node cannot say *which field* was wrong.
`provisioning_parse_config()` returns a single `bool`, so the handler can only
answer `MESH_VND_CFG_STATUS_BAD_CONTENT` (0x04) — the tablet shows
"Node từ chối: nội dung cấu hình không hợp lệ" and nothing more. That does at
least separate it from a decrypt failure or a node out of range, but it gives
the operator no way to guess that the SSID is one character too long.

The truncation was in a second place too. `wifi_manager_connect()` on the ACCESS
node did

```c
strlcpy((char *)wifi_config.sta.ssid, ssid, sizeof(wifi_config.sta.ssid));
```

`sta.ssid` is 32 octets and `strlcpy` always writes a NUL, so even a 32-character
SSID that got past the parser would have been cut to 31 and the join would have
failed against an AP that really does exist. `esp_wifi` reads `sta.ssid` as 32
octets and needs no terminator, so the copy is now length-checked and exact —
matching what `node_sensor_enviroment/src/wifi_manager.c` already did.

Both fixes are pinned by `test_config_ssid_length_boundary()`, added to
`test_prov_seal.c` on **both** nodes: it walks every SSID length from 1 to 32,
asserts the parse succeeds and round-trips, and asserts 33 is still refused.
Reverting `wifi_ssid` to `[32]` makes it abort at the 32-octet case, so it really
does cover the bug it was written for.

> `nvs_config.c` stores each field with its own `nvs_set_str` / `nvs_get_str`
> key, not as one blob, so widening the array needs no NVS migration.

### Provisioning field bounds no longer drift across the mesh — fixed 2026-08-26

Found while sweeping for more of the above. The gateway validated identifiers
with `Regex("[A-Za-z0-9][A-Za-z0-9_-]{0,127}")` — up to **128** characters —
while the nodes store `node_id[64]` and `room_id[64]`, i.e. 63 usable. `authKey`
had no length check on the gateway at all, and nothing anywhere compared the
assembled plaintext against the `message_length > 255` ceiling in
`provisioning_parse_config()`.

Nothing overflows — the firmware fails closed on every one of these, and answers
`MESH_VND_CFG_STATUS_BAD_CONTENT`. The problem is that the answer is the same
byte for all of them: an over-long room id was indistinguishable from a bad
gateway IP or a short auth key, and the credentials had already gone over the
air before anyone found out.

`MeshConfigSealer.sealConfig()` now checks each field against bounds mirrored
from `provisioning_parser.c` and `nvs_config.h` before it encrypts anything, and
throws with the offending field and its length named. `QrProvisioningCoordinator`
already caught `RuntimeException` around the encode; it now surfaces
`error.message` instead of just the exception class, so the operator sees
*which* field was wrong. The messages carry lengths only, never values, so no
credential reaches the UI or the log.

| field | node slot | accepted |
|---|---|---|
| `ssid` | `wifi_ssid[33]` | 1–32 |
| `password` | `wifi_pass[64]` | 8–63 |
| `gatewayIp` | `gateway_ip[16]` | 7–15 |
| `nodeId` | `node_id[64]` | 1–63 |
| `roomId` | `room_id[64]` | 1–63 |
| `authKey` | `auth_key[65]` | 32–64 |
| whole plaintext | `plaintext_buf[256]` | ≤ 255 |

`MeshConfigSealerTest.testSealConfigRejectsFieldsTheNodeCannotStore()` pins every
bound, and asserts a full 32-octet SSID is *accepted* so the check can never be
tightened past what the standard allows.

> Adding the bounds broke five existing tamper tests, which is itself the point:
> they had been sealing `"PASS"` (4 chars) and `"K1"` (2 chars) — values the node's
> parser would have rejected outright. They exercise GCM, not the bounds, so they
> now use the shortest genuinely provisionable inputs.

### QR node-id length cliff — fixed 2026-08-26

A second, still-latent way the QR could never appear. `prov_qr.h` declared

```c
#define PROV_QR_MAX_NODEID_LEN 16
#define PROV_QR_MAX_LEN 49          /* hardcoded literal */
```

but the string `prov_qr_format()` builds is
`"SH1:" (4) + type (3) + ":" (1) + node id + ":" (1) + Base32 OOB (26)`, i.e. **51** bytes
at the full 16-character node id. So every id of 15 or 16 characters passed
`is_valid_node_id()` and was then refused two lines later by
`if (needed > PROV_QR_MAX_LEN)`. `prov_qr_format()` returns a bare `false`, the pairing
FSM has nothing to display, and the node comes up unpairable with **no log line naming
the length** — the same silence as the PB-GATT bug above.

Nothing had tripped it because the shipped ids sit one character under the cliff:
`NODE-ACCESS-01` and `NODE-ENV-01` are 14 and 11 characters. The host test that claimed
to cover "the longest payload the pairing FSM can produce" also used a 14-character id,
so it agreed with the bug.

Fix: derive the bound instead of writing it down, in both nodes' `prov_qr.h`:

```c
#define PROV_QR_MAX_LEN (4 + 3 + 1 + PROV_QR_MAX_NODEID_LEN + 1 + PROV_QR_BASE32_LEN)
```

Every buffer is declared `PROV_QR_MAX_LEN + 1`, so they grow with it. `test_prov_seal.c`
now walks node-id lengths 1..16 through `prov_qr_format()` → `prov_qr_parse()` and checks
17 is rejected; `test_qr_render.c` carries a payload with a genuinely 16-character id, and
`qr_decode_roundtrip` feeds the resulting matrix to an independent decoder — 51 characters
still encode inside a Version 3 / ECC-M symbol (29×29) because the whole alphabet
(`A-Z`, `0-9`, `-`, `:`) stays in QR alphanumeric mode. On the gateway side
`QrPairingCodecTest` pins the same 1..16 range, so the two halves cannot drift apart from
either direction.

> 💡 This is why `is_valid_node_id()` rejects lowercase and underscores. Either one forces
> qrcodegen into byte mode, whose Version 3 / ECC-M capacity is 32 bytes — a 51-byte
> payload would no longer fit and the encode would fail, again silently.


## 🚀 Build, Flash & Deployment Guide

### A. ESP32 Peripheral Nodes (ESP-IDF 5.3.2 / PlatformIO)

> 🧭 **Use the PlatformIO virtualenv binary `~/.platformio/penv/bin/pio`.** A `pio` on `PATH`
> from a system package resolves a different Python and fails on this project.
>
> 🔌 **Serial port mapping on this bench** (verified by reading the boot banner, not by guessing):
> `/dev/ttyACM0` = **ACCESS** node, `/dev/ttyACM1` = **ENV** node. Confirm before every flash with
> `pio device list` — the mapping follows USB enumeration order, not the board.
>
> 📍 **Flash offset:** the `espressif32` builder mis-derives the app upload offset as
> `0x210000` (the `ota_0` slot) while the bootloader boots `factory` at `0x20000`.
> Each node wires a post-script in its `platformio.ini` to put it back:
> ACCESS → `extra_scripts = post:scripts/fix_espidf_upload_offset.py`;
> ENV → `board_upload.offset_address = 0x20000` + `extra_scripts = post:fix_app_upload_offset.py`.
> **Do not remove those hooks** — without them a flash "succeeds" and the board keeps
> running the previous firmware.

```bash
# Host unit tests first (no hardware needed)
cd node_rfid_finger_print/test && rm -rf build \
  && cmake -S . -B build && cmake --build build -j8 && ctest --test-dir build --output-on-failure
cd ../../node_sensor_enviroment/test && rm -rf build \
  && cmake -S . -B build && cmake --build build -j8 && ctest --test-dir build --output-on-failure

# 1. Build and flash the Access Control Node.
#    NEVER use /dev/ttyACM0 or /dev/ttyACM1: the two boards do not enumerate in a
#    stable order across replugs and reboots, and flashing the wrong one is a SILENT
#    failure -- both images boot, the node just finds none of its peripherals.
#    Always address a board by its fixed USB serial.
cd ../../node_rfid_finger_print
~/.platformio/penv/bin/pio run
~/.platformio/penv/bin/pio run -t upload \
  --upload-port /dev/serial/by-id/usb-1a86_USB_Single_Serial_<ACCESS_USB_SERIAL>-if00

# 2. Build and flash the Environment Sensor Node
cd ../node_sensor_enviroment
~/.platformio/penv/bin/pio run
~/.platformio/penv/bin/pio run -t upload \
  --upload-port /dev/serial/by-id/usb-1a86_USB_Single_Serial_<ENV_USB_SERIAL>-if00

# Monitor serial output (expect "Hash of data verified." then a 0x20000 boot):
~/.platformio/penv/bin/pio device monitor -b 115200 \
  --port /dev/serial/by-id/usb-1a86_USB_Single_Serial_<ACCESS_USB_SERIAL>-if00
```

A good flash ends with `Wrote … at 0x00020000` and `Hash of data verified.`, and the node's
next boot logs `boot: Loaded app from partition at offset 0x20000`.

---

### B. Gateway System App (AOSP Android 15 on Raspberry Pi 4)

> 🧱 **Soong only.** The app is a `priv-app` built by the AOSP tree via `Android.bp`.
> `app/build.gradle` is kept only so an IDE can index the sources; **it is not the
> shipping build** and its `res/` tree is a mirror of the real `res_smarthome/`.
>
> 🎯 **Lunch combo:** `aosp_rpi4-bp1a-userdebug` — it **must match the release config
> the device image was built with**. The running Pi 4 reports
> `ro.build.id=BP1A.250505.005`, `ro.build.version.sdk=35`, `ro.build.version.codename=REL`.
>
> ⛔ **Do not switch to `aosp_rpi4-trunk_staging-userdebug`.** It is tempting because
> `device/brcm/rpi4/AndroidProducts.mk` lists only the `trunk_staging` combos in
> `COMMON_LUNCH_CHOICES` — but that variable is only the interactive `lunch` menu, not a
> whitelist. `bp1a` is a real, separately selectable `TARGET_RELEASE`
> (`build/release/release_configs/bp1a.textproto`). `trunk_staging` leaves the SDK
> **unfinalized**, so the APK declares the `Baklava` codename and the device's
> PackageManager silently rejects it at boot scan:
>
> ```
> W PackageManager: Failed to parse /system/priv-app/SmartHomeSystem:
>     Requires development platform Baklava but this is a release platform.
> W PackageManager: System package com.android.smarthome no longer exists;
>     its data will be wiped
> ```
>
> The failure mode is nasty: the APK pushes fine, `am start` appears to work before the
> reboot, and only after the next boot does the package vanish from `pm list packages`
> **and lose its `/data` directory**. Verify with `adb shell getprop ro.build.id` before
> building.
>
> 🚧 **`ALLOW_MISSING_DEPENDENCIES=true` is required.** `device/brcm/rpi4/aosp_rpi4.mk`
> lists `com.android.ranging` in `PRODUCT_PACKAGES`, which this tree does not provide;
> without the flag `ckati` aborts during product config with
> `includes non-existent modules in PRODUCT_PACKAGES` — a tree-level issue, not an app one.

#### Step 1: Sync Source Code to AOSP Tree
```bash
rsync -av --exclude='.git' --exclude='out' --exclude='.gradle' \
  /home/huynn/smart_home/SmartHomeSystem/ \
  /home/huynn/aosp/source/packages/apps/SmartHomeSystem/
```

#### Step 2: Compile with Soong Build System
```bash
cd /home/huynn/aosp/source
source build/envsetup.sh
lunch aosp_rpi4-bp1a-userdebug   # must match ro.build.id on the device (BP1A…)
ALLOW_MISSING_DEPENDENCIES=true m SmartHomeSystem

# Equivalent one-liner (the script now pins the same combo and flag):
bash scripts/build_smarthome.sh SmartHomeSystem
```

Only one Soong process may run at a time: it holds `out/.lock`, and a second `m`
fails with `Tried to lock out/.lock, but timed out polling every 1s until 10s`.
That is a queueing message, not a build error — check with
`fuser -v /home/huynn/aosp/source/out/.lock` and wait for the running build.

Artifact:
`out/target/product/rpi4/system/priv-app/SmartHomeSystem/SmartHomeSystem.apk`

#### Step 3: Deploy Over Wi-Fi to Raspberry Pi 4
Connect your development machine and Raspberry Pi 4 to the same local network:
```bash
# From the repo (pushes APK + odex/vdex, chcon's it, regrants runtime perms,
# then restarts DashboardActivity):
bash /home/huynn/smart_home/deploy_aosp.sh 192.168.x.122:33973

# Or the AOSP-tree helper:
bash /home/huynn/aosp/source/scripts/install_smarthome.sh 192.168.x.122
```
The adb port is assigned by the device and changes across reboots — run
`adb connect <ip>:<port>` and confirm with `adb devices` before deploying.

#### Step 4: Verify Live Status & Capture Screenshot
```bash
DEV=192.168.x.122:33973

# Real-time AI face recognition & camera logs:
adb -s $DEV logcat -d | grep -E "FacePipeline|CameraAccess|YuNet" | tail -n 30

# QR provisioning path (scanner -> Sealed v2 OP_SET_CONFIG):
adb -s $DEV logcat -d | grep -E "QrProvisioning|MeshConfigSealer|NordicMesh" | tail -n 40

# Capture live screen:
adb -s $DEV exec-out screencap -p > /tmp/rpi4_live_screen.png
```

#### Gateway unit tests

`SmartHomeSystemUnitTests` is a `java_test_host` module — a plain JVM run, no device and no
emulator. It builds alongside the app:

```bash
cd /home/huynn/aosp/source
bash scripts/build_smarthome.sh SmartHomeSystemUnitTests

CP=out/host/linux-x86/testcases/SmartHomeSystemUnitTests/SmartHomeSystemUnitTests.jar
CP=$CP:out/soong/.intermediates/external/kotlinc/kotlin-stdlib/linux_glibc_common/local-combined/kotlin-stdlib.jar
CP=$CP:out/soong/.intermediates/prebuilts/misc/common/json/json-prebuilt/linux_glibc_common/local-combined/json-prebuilt.jar
CP=$CP:out/soong/.intermediates/external/junit/junit/linux_glibc_common/javac/junit.jar
CP=$CP:out/soong/.intermediates/external/hamcrest/hamcrest-core/hamcrest/linux_glibc_common/javac/hamcrest.jar

CLASSES=$(unzip -l "${CP%%:*}" | grep -oP 'com/android/smarthome/\S+Test\.class' \
          | sed 's#/#.#g; s#\.class##' | sort -u | tr '\n' ' ')
prebuilts/jdk/jdk21/linux-x86/bin/java -cp "$CP" org.junit.runner.JUnitCore $CLASSES
# OK (103 tests)
```

> ⚠️ **Anything a test touches must be listed in the module's `srcs`.** The module is a
> pure JVM target: it has no `android.*` classes and no app dependencies on its classpath,
> so a test whose subject is missing fails with `package <X> does not exist` and the whole
> module stops compiling — every other test in it stops running too, silently, because
> `m SmartHomeSystem` still succeeds.
>
> That is exactly what had happened to `QrCodeScannerTest`: its subject, `QrCodeScanner`,
> pulls in `android.graphics.Bitmap` and ZXing and so can never be listed. Fixed on
> 2026-08-26 by splitting the pure wire-format half into
> `camera/QrPairingCodec.kt` (`ParsedQrPayload`, `parseQrData`, `isValidNodeId`,
> `decodeBase32`) with `QrCodeScanner` keeping only the frame decoding and delegating.
> Keep new parsing logic in `QrPairingCodec` — moving it back into `QrCodeScanner` drops
> it out of the test build again.

