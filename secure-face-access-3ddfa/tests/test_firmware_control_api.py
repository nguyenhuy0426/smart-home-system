"""Live checks on the ESP32-CAM control API's trust boundary.

These talk to real hardware, so they are opt-in: set ``FACE_ACCESS_BOARD_IP`` to
the board's address on the LAN. Without it the module skips.

What they pin down is the boundary between the setup AP and the station link.
Provisioning is only safe over the setup AP, which is WPA2 and exists only
during setup. Reachable from the LAN instead, it lets anyone on the network
move the camera onto their own access point — and a failed join there strands
the board in AP mode with no AP running, off the network until it is power
cycled. ``/forget`` has the same shape of problem: an unauthenticated reboot
lever for any device on the LAN.
"""

from __future__ import annotations

import json
import os
import urllib.error
import urllib.parse
import urllib.request
from typing import Any

import pytest

BOARD_IP = os.environ.get("FACE_ACCESS_BOARD_IP", "").strip()
CONTROL_TOKEN = os.environ.get("FACE_ACCESS_BOARD_TOKEN", "").strip()

pytestmark = pytest.mark.skipif(
    not BOARD_IP,
    reason="set FACE_ACCESS_BOARD_IP to run the live control-API checks",
)

TIMEOUT_SECONDS = 10.0


def _call(
    method: str,
    path: str,
    *,
    fields: dict[str, str] | None = None,
    headers: dict[str, str] | None = None,
) -> tuple[int, dict[str, Any]]:
    """Send one request and return the status and decoded body.

    A refusal is a response, not an exception, so `HTTPError` is unwrapped here
    rather than raised — the assertions are about the status the board chose.
    """
    body = urllib.parse.urlencode(fields).encode() if fields else None
    request = urllib.request.Request(
        f"http://{BOARD_IP}{path}", data=body, headers=headers or {}, method=method
    )
    try:
        with urllib.request.urlopen(request, timeout=TIMEOUT_SECONDS) as response:
            return response.status, json.loads(response.read(8192))
    except urllib.error.HTTPError as exc:
        return exc.code, json.loads(exc.read(8192))


def _status() -> dict[str, Any]:
    _, payload = _call("GET", "/status")
    return payload


def test_status_answers_over_the_station_link() -> None:
    code, payload = _call("GET", "/status")

    assert code == 200
    assert payload["connected"] is True
    assert payload["ip"] == BOARD_IP


def test_provision_is_refused_over_the_station_link() -> None:
    """The LAN must not be able to move the board to another network.

    The SSID below does not exist. On firmware that accepts this, the board
    spends 15 s trying to join it and then drops off the LAN entirely, which is
    the denial of service this test exists to prevent.
    """
    before = _status()

    code, payload = _call(
        "POST",
        "/provision",
        fields={"ssid": "no-such-network-9f3a", "password": "irrelevant"},
    )

    assert code == 403, "provisioning must only be reachable over the setup AP"
    assert payload["status"] == "error"

    after = _status()
    assert after["connected"] is True, "the board left its network"
    assert after["ssid"] == before["ssid"]


def test_forget_is_refused_without_the_control_token() -> None:
    """An unauthenticated reboot lever for anyone on the LAN is not acceptable."""
    code, payload = _call("POST", "/forget")

    assert code == 401
    assert payload["status"] == "error"

    assert _status()["connected"] is True, "the board rebooted anyway"


def test_forget_is_refused_with_a_wrong_control_token() -> None:
    code, _ = _call("POST", "/forget", headers={"X-Control-Token": "wrong-token"})

    assert code == 401
    assert _status()["connected"] is True


@pytest.mark.skipif(
    not CONTROL_TOKEN,
    reason="set FACE_ACCESS_BOARD_TOKEN to exercise the accepted path",
)
def test_status_does_not_leak_the_control_token() -> None:
    assert CONTROL_TOKEN not in json.dumps(_status())
