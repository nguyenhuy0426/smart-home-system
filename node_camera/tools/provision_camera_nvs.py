#!/usr/bin/env python3
"""Provision camera NVS through no-echo prompts and a RAM-backed image.

Sensitive values are never accepted on argv and are never printed. The tool
writes only the 0x4000-byte NVS partition at 0x9000; it does not erase flash or
write the application/OTA partitions. Two non-secret one-shot flags make the
next boot exercise BLE readiness, the application commit worker, clean BLE
shutdown, BT memory release, and only then Wi-Fi/storage startup.
"""

from __future__ import annotations

import argparse
import csv
import getpass
import glob
import ipaddress
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
from typing import Callable


PROJECT = Path(__file__).resolve().parents[1]
DEFAULT_PORT = Path("/dev/serial/by-id/usb-1a86_USB_Serial-if00-port0")
EXPECTED_TTY = Path("/dev/ttyUSB0")
EXPECTED_USB_VENDOR = "1a86"
EXPECTED_USB_MODEL = "7523"
EXPECTED_USB_SERIAL = "1a86_USB_Serial"
NVS_OFFSET = "0x9000"
NVS_SIZE = "0x4000"
IDENTITY = re.compile(r"[A-Za-z0-9_.-]{1,63}\Z")
HEX_KEY = re.compile(r"[0-9A-Fa-f]{64}\Z")


class ProvisionError(RuntimeError):
    pass


def hidden(prompt: str, validator: Callable[[str], bool], message: str) -> str:
    value = getpass.getpass(prompt)
    if not validator(value):
        raise ProvisionError(message)
    return value


def valid_ssid(value: str) -> bool:
    try:
        encoded = value.encode("utf-8")
    except UnicodeEncodeError:
        return False
    return 0 < len(encoded) <= 32 and all(ord(ch) >= 0x20 and ord(ch) != 0x7F
                                          for ch in value)


def valid_password(value: str) -> bool:
    return 8 <= len(value) <= 63 and all(0x20 <= ord(ch) <= 0x7E for ch in value)


def valid_ipv4(value: str) -> bool:
    try:
        return str(ipaddress.IPv4Address(value)) == value
    except ipaddress.AddressValueError:
        return False


def valid_port(value: str) -> bool:
    return value.isdecimal() and 1 <= int(value) <= 65535


def valid_mode(value: str) -> bool:
    return value in {"continuous", "periodic"}


def valid_format_mode(value: str) -> bool:
    return value in {"disabled", "enabled"}


def valid_positive_int(value: str) -> bool:
    return value.isdecimal() and int(value) > 0


def locate_esptool() -> Path:
    candidates = sorted(glob.glob(
        "/home/huynn/.platformio/packages/tool-esptoolpy@src-*/esptool.py"
    ))
    if not candidates:
        raise ProvisionError("PlatformIO esptool 4.x was not found")
    return Path(candidates[-1])


def validate_port(port: Path) -> Path:
    if not port.is_symlink():
        raise ProvisionError(f"required by-id serial link is missing: {port}")
    resolved = port.resolve(strict=True)
    if resolved != EXPECTED_TTY:
        raise ProvisionError(
            f"port numbering changed: {port} resolves to {resolved}, expected {EXPECTED_TTY}"
        )
    try:
        identity = subprocess.run(
            ["udevadm", "info", "--query=property", "--name", str(resolved)],
            check=False, capture_output=True, text=True, timeout=5,
        )
    except subprocess.TimeoutExpired:
        raise ProvisionError("timed out while verifying the USB serial identity") from None
    if identity.returncode != 0:
        raise ProvisionError("udev could not verify the USB serial identity")
    properties = {}
    for line in identity.stdout.splitlines():
        key, separator, value = line.partition("=")
        if separator:
            properties[key] = value
    if (properties.get("ID_VENDOR_ID") != EXPECTED_USB_VENDOR or
            properties.get("ID_MODEL_ID") != EXPECTED_USB_MODEL or
            properties.get("ID_SERIAL") != EXPECTED_USB_SERIAL):
        raise ProvisionError("the resolved port is not the expected CH340 camera adapter")
    return resolved


def collect_values() -> dict[str, str | int]:
    values: dict[str, str | int] = {}
    values["wifi_ssid"] = hidden("Wi-Fi SSID (hidden): ", valid_ssid,
                                  "SSID must be 1..32 UTF-8 bytes")
    values["wifi_pass"] = hidden("Wi-Fi password (hidden): ", valid_password,
                                  "password must be 8..63 printable ASCII characters")
    values["gateway_ip"] = hidden("Gateway IPv4 (hidden): ", valid_ipv4,
                                   "gateway must be a canonical IPv4 address")
    values["gateway_port"] = int(hidden("Gateway port (hidden): ", valid_port,
                                                 "gateway port must be 1..65535"))
    values["node_id"] = hidden("Node ID (hidden): ",
                                lambda value: IDENTITY.fullmatch(value) is not None,
                                "node ID must use 1..63 letters, digits, '.', '-', '_' characters")
    values["room_id"] = hidden("Room ID (hidden): ",
                                lambda value: IDENTITY.fullmatch(value) is not None,
                                "room ID must use 1..63 letters, digits, '.', '-', '_' characters")
    values["snapshot_port"] = int(hidden("Snapshot HTTP port (hidden): ",
                                                  valid_port, "port must be 1..65535"))
    values["rtsp_port"] = int(hidden("RTSP port (hidden): ", valid_port,
                                              "port must be 1..65535"))
    if values["snapshot_port"] == values["rtsp_port"]:
        raise ProvisionError("snapshot and RTSP ports must differ")
    auth_key = hidden("64-hex camera authentication key (hidden): ",
                      lambda value: HEX_KEY.fullmatch(value) is not None,
                      "camera authentication key must be exactly 64 hexadecimal characters")
    confirmation = hidden("Repeat camera authentication key (hidden): ",
                          lambda value: HEX_KEY.fullmatch(value) is not None,
                          "camera authentication key confirmation is invalid")
    if auth_key != confirmation:
        raise ProvisionError("camera authentication key confirmation did not match")
    values["auth_key"] = auth_key

    mode = hidden("SD recording mode, continuous or periodic (hidden): ",
                  valid_mode, "SD mode must be continuous or periodic")
    values["sd_policy"] = 1 if mode == "continuous" else 2
    if mode == "periodic":
        interval_seconds = int(hidden("SD interval seconds (hidden): ",
                                      valid_positive_int,
                                      "SD interval must be a positive integer"))
        if interval_seconds > 4_294_967:
            raise ProvisionError("SD interval is too large")
        values["sd_interval"] = interval_seconds * 1000
    else:
        values["sd_interval"] = 0
    retention_mib = int(hidden("SD retention limit MiB (hidden): ",
                               valid_positive_int,
                               "retention limit must be a positive integer"))
    if retention_mib > 0xFFFFFFFF:
        raise ProvisionError("retention limit must fit the NVS u32 MiB setting")
    values["sd_max_bytes"] = retention_mib * 1024 * 1024
    values["sd_retention_mib"] = retention_mib
    minimum_free_mib = int(hidden("SD minimum free reserve MiB (hidden): ",
                                  valid_positive_int,
                                  "minimum free reserve must be a positive integer"))
    if minimum_free_mib > 0xFFFFFFFF:
        raise ProvisionError("minimum free reserve must fit the NVS u32 MiB setting")
    values["sd_min_free_mib"] = minimum_free_mib
    format_mode = hidden(
        "Automatic format on qualified full/corrupt recovery, disabled or enabled (hidden): ",
        valid_format_mode,
        "automatic format mode must be exactly disabled or enabled",
    )
    values["sd_auto_format_on_full"] = 1 if format_mode == "enabled" else 0
    failure_limit = int(hidden("Qualified failures before format recovery (hidden): ",
                               valid_positive_int,
                               "format failure limit must be a positive integer"))
    if failure_limit > 16:
        raise ProvisionError("format failure limit must be at most 16")
    values["sd_format_failure_limit"] = failure_limit
    return values


def write_csv(path: Path, values: dict[str, str | int]) -> None:
    rows = [
        ("storage", "namespace", "", ""),
        ("wifi_ssid", "data", "string", values["wifi_ssid"]),
        ("wifi_pass", "data", "string", values["wifi_pass"]),
        ("gateway_ip", "data", "string", values["gateway_ip"]),
        ("gateway_port", "data", "u16", values["gateway_port"]),
        ("node_id", "data", "string", values["node_id"]),
        ("room_id", "data", "string", values["room_id"]),
        ("snapshot_port", "data", "u16", values["snapshot_port"]),
        ("rtsp_port", "data", "u16", values["rtsp_port"]),
        ("auth_key", "data", "string", values["auth_key"]),
        ("provisioned", "data", "u8", 1),
        ("ble_boot", "data", "u8", 1),
        ("local_commit", "data", "u8", 1),
        ("sd_enabled", "data", "u8", 1),
        ("sd_policy", "data", "u8", values["sd_policy"]),
        ("sd_interval", "data", "u32", values["sd_interval"]),
        ("sd_max_bytes", "data", "u64", values["sd_max_bytes"]),
        ("sd_ret_mib", "data", "u32", values["sd_retention_mib"]),
        ("sd_min_free", "data", "u32", values["sd_min_free_mib"]),
        ("sd_auto_fmt", "data", "u8", values["sd_auto_format_on_full"]),
        ("sd_fmt_fail", "data", "u8", values["sd_format_failure_limit"]),
        ("web_enabled", "data", "u8", 0),
    ]
    with path.open("w", encoding="utf-8", newline="") as output:
        writer = csv.writer(output, lineterminator="\n")
        writer.writerow(("key", "type", "encoding", "value"))
        writer.writerows(rows)
    path.chmod(0o600)


def run_checked(command: list[str], timeout_seconds: int) -> None:
    try:
        completed = subprocess.run(
            command, cwd=PROJECT, check=False, timeout=timeout_seconds
        )
    except subprocess.TimeoutExpired:
        raise ProvisionError(
            f"command exceeded the bounded {timeout_seconds}-second timeout"
        ) from None
    if completed.returncode != 0:
        raise ProvisionError(f"command failed with exit code {completed.returncode}")


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Securely provision only the ESP32-CAM NVS partition"
    )
    parser.add_argument("--port", type=Path, default=DEFAULT_PORT,
                        help="verified /dev/serial/by-id link; no credentials are accepted on argv")
    args = parser.parse_args()
    values: dict[str, str | int] = {}
    old_umask = os.umask(0o077)
    try:
        resolved = validate_port(args.port)
        print(f"verified_port={args.port} resolved={resolved}")
        values = collect_values()
        confirmation = input(
            "Type PROVISION to write only NVS 0x9000..0xCFFF (application 0x10000 is untouched): "
        )
        if confirmation != "PROVISION":
            raise ProvisionError("provisioning cancelled")
        resolved = validate_port(args.port)
        print(f"upload_boundary_port_verified={resolved}")
        ram_root = Path("/dev/shm")
        if not ram_root.is_dir():
            raise ProvisionError("RAM-backed /dev/shm is unavailable")
        with tempfile.TemporaryDirectory(prefix="camera-nvs-", dir=ram_root) as temporary:
            directory = Path(temporary)
            csv_path = directory / "camera.csv"
            image_path = directory / "camera-nvs.bin"
            write_csv(csv_path, values)
            run_checked([
                sys.executable, "-m", "esp_idf_nvs_partition_gen", "generate",
                str(csv_path), str(image_path), NVS_SIZE,
            ], 30)
            image_path.chmod(0o600)
            if image_path.stat().st_size != int(NVS_SIZE, 0):
                raise ProvisionError("generated NVS image has the wrong size")
            esptool = locate_esptool()
            run_checked([
                sys.executable, str(esptool), "--chip", "esp32", "--port",
                str(args.port), "--baud", "460800", "write_flash", NVS_OFFSET,
                str(image_path),
            ], 120)
        print("provisioning succeeded; sensitive temporary files were removed from RAM")
        return 0
    except (ProvisionError, OSError) as error:
        print(f"provisioning failed: {error}", file=sys.stderr)
        return 1
    except KeyboardInterrupt:
        print("provisioning interrupted", file=sys.stderr)
        return 130
    finally:
        for key in tuple(values):
            values[key] = ""
        os.umask(old_umask)


if __name__ == "__main__":
    raise SystemExit(main())
