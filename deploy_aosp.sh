#!/usr/bin/env bash
set -euo pipefail

APK="/home/huynn/aosp/source/out/target/product/rpi4/system/priv-app/SmartHomeSystem/SmartHomeSystem.apk"
ODEX="/home/huynn/aosp/source/out/target/product/rpi4/system/priv-app/SmartHomeSystem/oat/arm64/SmartHomeSystem.odex"
VDEX="/home/huynn/aosp/source/out/target/product/rpi4/system/priv-app/SmartHomeSystem/oat/arm64/SmartHomeSystem.vdex"
DEVICE_ENDPOINT="${1:-192.168.16.122:33973}"

if [[ ! -f "$APK" ]]; then
    echo "Error: APK not found at $APK. Run build first."
    exit 1
fi

echo "=== SmartHomeSystem Deployer ==="
echo "Target: $DEVICE_ENDPOINT"

adb connect "$DEVICE_ENDPOINT" || true

echo "Remounting / as read-write..."
adb -s "$DEVICE_ENDPOINT" shell "su 0 mount -o remount,rw / 2>/dev/null || mount -o remount,rw /"

echo "Pushing APK and runtime files to /data/local/tmp/..."
adb -s "$DEVICE_ENDPOINT" push "$APK" /data/local/tmp/SmartHomeSystem.apk
if [[ -f "$ODEX" ]]; then
    adb -s "$DEVICE_ENDPOINT" push "$ODEX" /data/local/tmp/SmartHomeSystem.odex
fi
if [[ -f "$VDEX" ]]; then
    adb -s "$DEVICE_ENDPOINT" push "$VDEX" /data/local/tmp/SmartHomeSystem.vdex
fi

echo "Copying to /system/priv-app/SmartHomeSystem/..."
adb -s "$DEVICE_ENDPOINT" shell "su 0 mkdir -p /system/priv-app/SmartHomeSystem/oat/arm64"
adb -s "$DEVICE_ENDPOINT" shell "su 0 cp /data/local/tmp/SmartHomeSystem.apk /system/priv-app/SmartHomeSystem/SmartHomeSystem.apk"
if [[ -f "$ODEX" ]]; then
    adb -s "$DEVICE_ENDPOINT" shell "su 0 cp /data/local/tmp/SmartHomeSystem.odex /system/priv-app/SmartHomeSystem/oat/arm64/SmartHomeSystem.odex"
fi
if [[ -f "$VDEX" ]]; then
    adb -s "$DEVICE_ENDPOINT" shell "su 0 cp /data/local/tmp/SmartHomeSystem.vdex /system/priv-app/SmartHomeSystem/oat/arm64/SmartHomeSystem.vdex"
fi

adb -s "$DEVICE_ENDPOINT" shell "su 0 chmod 644 /system/priv-app/SmartHomeSystem/SmartHomeSystem.apk"
adb -s "$DEVICE_ENDPOINT" shell "su 0 chcon u:object_r:system_file:s0 /system/priv-app/SmartHomeSystem/SmartHomeSystem.apk 2>/dev/null || true"
adb -s "$DEVICE_ENDPOINT" shell "su 0 sync"

# Grant permissions. No ACCESS_*_LOCATION here: BLUETOOTH_SCAN is declared
# neverForLocation, so BLE mesh discovery works with the location toggle off and
# the app needs no location permission at all.
adb -s "$DEVICE_ENDPOINT" shell "pm grant com.android.smarthome android.permission.CAMERA 2>/dev/null || true"
adb -s "$DEVICE_ENDPOINT" shell "pm grant com.android.smarthome android.permission.BLUETOOTH_CONNECT 2>/dev/null || true"
adb -s "$DEVICE_ENDPOINT" shell "pm grant com.android.smarthome android.permission.BLUETOOTH_SCAN 2>/dev/null || true"
adb -s "$DEVICE_ENDPOINT" shell "pm grant com.android.smarthome android.permission.BLUETOOTH_ADVERTISE 2>/dev/null || true"

echo "Restarting app..."
adb -s "$DEVICE_ENDPOINT" shell "su 0 am force-stop com.android.smarthome && su 0 am start -n com.android.smarthome/.gateway.ui.DashboardActivity --ez preview_mode true"

echo "=== Deployment Succeeded! ==="
