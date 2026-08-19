# Offline face access handoff

Validated on 2026-08-09 from branch feat/offline-access.

## Implemented path

Camera2 CSI preview -> YuNet -> tracker and quality -> SFace -> PAD -> randomized
head turn -> temporal consensus -> Mesh challenge -> Android Keystore P-256
signature -> Nordic Mesh vendor message.

The Activity and ML pipeline never drive a relay. FaceAssertionCoordinator only
submits evidence to BleMeshService; the ESP32 relay-owner must validate the
one-shot challenge, pinned key/model hash, signature and deadline.

Nordic Mesh 3.4.0 is vendored and NordicMeshController implements PB-GATT and
Mesh Proxy service discovery, MTU negotiation, CCCD notification setup,
segmented writes, bounded reconnect and strict vendor-payload decoding.

## Gates that remain closed

- MODEL_MANIFEST.json keeps face_unlock_enabled=false until Raspberry Pi 4
  PAD/identity calibration meets the documented APCER/BPCER gates.
- The ESP32 verifier is tested, but no remote public-key replacement API is
  enabled. Trust bootstrap must be a master-PIN-authorized physical transaction.
- After PB-GATT provisioning, the controller reconnects through a proxy and
  sends AppKey Add followed by vendor Model App Bind; any negative status keeps
  the access path closed.
- access_node_address (1..0x7fff) must exist in protected deployment secrets.
- Node wall time must be valid because challenge time checks remain enabled.

## Reproducible verification

    ANDROID_HOME=/home/huynn/Android/Sdk ./gradlew testDebugUnitTest assembleDebug
    cmake -S test -B /tmp/node-access-tests -DCMAKE_BUILD_TYPE=Debug
    cmake --build /tmp/node-access-tests -j2
    ctest --test-dir /tmp/node-access-tests --output-on-failure
    pio run -e esp32-s3-devkitc-1
    pio run -e esp32-s3-devkitc-1 -t upload --upload-port /dev/ttyACM0

Observed after final upload: factory offset 0x20000, relay GPIO4 safe OFF, RC522
detected, TZM1026 user count 3, and PB-ADV failure followed by PB-GATT success.
MPR121 and OLED returned no ACK because they were not connected.

The AOSP copy is /home/huynn/aosp/source/packages/apps/SmartHomeSystem. Soong
bootstrap is blocked before this module by the unrelated property
hardware/interfaces/hello/aidl/Android.bp:9 backend.cpp.enable.
