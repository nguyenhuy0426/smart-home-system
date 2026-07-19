#!/usr/bin/env python3
"""Request the one-shot BLE reconfiguration boot without exposing the key."""

from __future__ import annotations

import argparse
import http.client
import ipaddress
import json
from urllib.parse import urlsplit

from secure_auth_prompt import SecureInputError, prompt_auth_key

PATH = "/api/provisioning/ble-reboot"


def parse_url(value: str) -> tuple[str, int]:
    parts = urlsplit(value)
    if parts.scheme != "http" or parts.username or parts.password:
        raise ValueError("URL must use http and contain no embedded credentials")
    if parts.path != PATH or parts.query or parts.fragment or parts.hostname is None:
        raise ValueError(f"URL path must be exactly {PATH}")
    address = ipaddress.ip_address(parts.hostname)
    if address.version != 4:
        raise ValueError("URL host must be an IPv4 literal")
    port = parts.port if parts.port is not None else 80
    if not 1 <= port <= 65535:
        raise ValueError("URL port must be in 1..65535")
    return str(address), port


def main() -> int:
    parser = argparse.ArgumentParser(
        description="Authenticate and reboot the Node Camera once into BLE-exclusive reconfiguration mode."
    )
    parser.add_argument("--url", required=True,
                        help=f"http://DEVICE-IP:PORT{PATH}")
    parser.add_argument("--timeout", type=float, default=5.0)
    args = parser.parse_args()
    if not 0.5 <= args.timeout <= 30.0:
        parser.error("--timeout must be in 0.5..30 seconds")
    try:
        host, port = parse_url(args.url)
    except ValueError as exc:
        parser.error(str(exc))
    key = ""
    connection: http.client.HTTPConnection | None = None
    try:
        key = prompt_auth_key()
        connection = http.client.HTTPConnection(host, port, timeout=args.timeout)
        connection.request("POST", PATH, body=b"", headers={
            "X-SmartHome-Auth": key,
            "Content-Length": "0",
            "Accept": "application/json",
            "Connection": "close",
        })
        response = connection.getresponse()
        body = response.read(2048)
        if response.status != 200:
            raise RuntimeError(f"HTTP {response.status}: {body.decode('utf-8', 'replace')}")
        payload = json.loads(body)
        if payload.get("accepted") is not True or \
                payload.get("secrets_in_response") is not False:
            raise RuntimeError("device did not confirm the fail-closed reboot request")
        print(json.dumps(payload, sort_keys=True))
        return 0
    except (SecureInputError, OSError, http.client.HTTPException,
            RuntimeError, ValueError, json.JSONDecodeError) as exc:
        parser.exit(4, f"BLE reboot request failed: {exc}\n")
    finally:
        key = ""
        if connection is not None:
            connection.close()


if __name__ == "__main__":
    raise SystemExit(main())
