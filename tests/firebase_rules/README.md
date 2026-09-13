# Realtime Database rules tests

Regression tests for `database.rules.json`. They replay the exact writes the mobile app
(`HomeManagementRepository`, `RoomRepository`, `QrProvisioningRepository`, `DeviceRepository`,
`CommandRepository`, `RoomCameraRepository`) and the AOSP gateway (`Repositories.kt`,
`SmartHomeGatewayService`) issue, and assert that each is allowed while every
cross-tenant access stays denied.

```bash
cd tests/firebase_rules
npm install
export JAVA_HOME=/usr/lib/jvm/java-21-openjdk-amd64   # emulator needs a JRE
npx firebase-tools emulators:exec --only database --project demo-smarthome \
  --config ../../firebase.json "node rules.test.js"
```

The run prints one row per scenario comparing the old
`SmartHomeSystem/config/firebase_database.rules.example.json` against the deployed
`database.rules.json`, and exits non-zero if any scenario misbehaves.
