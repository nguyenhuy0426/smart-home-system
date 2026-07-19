#!/usr/bin/env python3
"""Derive the device-specific provisioning AP passphrase without key argv."""

from __future__ import annotations

import argparse
import hashlib
import hmac
import re

from secure_auth_prompt import SecureInputError, prompt_auth_key, write_secret_to_tty

SSID_RE = re.compile(r"NodeCam-[0-9A-F]{6}")


def derive(auth_key: str, ssid: str) -> str:
    message = f"node-camera-provisioning-v1:{ssid}".encode("ascii")
    return hmac.new(bytes.fromhex(auth_key), message, hashlib.sha256).hexdigest()[:24]


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Derive a Node Camera provisioning AP passphrase from a no-echo camera key prompt."
    )
    parser.add_argument("--ssid", required=True, help="broadcast NodeCam-XXXXXX SSID")
    args = parser.parse_args()
    if SSID_RE.fullmatch(args.ssid) is None:
        parser.error("--ssid must match NodeCam-XXXXXX with six uppercase hex digits")
    key = ""
    password = ""
    try:
        key = prompt_auth_key()
        password = derive(key, args.ssid)
        write_secret_to_tty("Provisioning AP password (do not record)", password)
        return 0
    except SecureInputError as exc:
        parser.exit(3, f"secure input error: {exc}\n")
    finally:
        key = ""
        password = ""


if __name__ == "__main__":
    raise SystemExit(main())
