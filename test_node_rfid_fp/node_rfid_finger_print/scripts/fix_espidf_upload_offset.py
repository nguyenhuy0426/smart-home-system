"""Keep PlatformIO's esptool offset aligned with ESP-IDF's partition output.

The installed pioarduino espressif32 platform mutates ESP32_APP_OFFSET while
parsing custom OTA tables during its size pre-action. ESP-IDF already emits the
authoritative factory-app offset in flasher_args.json, so restore that value at
the final upload pre-action instead of duplicating a hard-coded address here.
"""

import json
import os

Import("env")  # type: ignore[name-defined]  # Provided by PlatformIO/SCons.


def use_espidf_app_offset(source, target, env):
    args_path = os.path.join(env.subst("$BUILD_DIR"), "flasher_args.json")
    if not os.path.isfile(args_path):
        print("ERROR: ESP-IDF flasher_args.json is missing; refusing unsafe upload")
        env.Exit(1)
        return
    with open(args_path, encoding="utf-8") as args_file:
        flasher_args = json.load(args_file)
    app = flasher_args.get("app", {})
    offset = app.get("offset")
    if not isinstance(offset, str) or not offset.startswith("0x"):
        print("ERROR: ESP-IDF app offset is invalid; refusing unsafe upload")
        env.Exit(1)
        return
    env.Replace(ESP32_APP_OFFSET=offset)
    print("Using ESP-IDF factory app upload offset %s" % offset)


env.AddPreAction("upload", use_espidf_app_offset)
