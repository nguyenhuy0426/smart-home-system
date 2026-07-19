#!/usr/bin/env python3
from __future__ import annotations

import http.client
import json
import threading
import time
import unittest
from pathlib import Path
from typing import Mapping, Optional

import sys

HERE = Path(__file__).resolve().parent
if str(HERE) not in sys.path:
    sys.path.insert(0, str(HERE))

from monitor import (  # noqa: E402
    BoundedThreadingHTTPServer,
    DashboardHandler,
    LatestFrame,
    RtspEndpoint,
    validate_jpeg,
)


TEST_JPEG = (
    b"\xff\xd8"
    b"\xff\xc0\x00\x11\x08\x00\x01\x00\x02\x03\x01\x11\x00\x02\x11\x00\x03\x11\x00"
    b"\xff\xda\x00\x0c\x03\x01\x00\x02\x11\x03\x11\x00\x3f\x00\x00"
    b"\xff\xd9"
)


class FakeController:
    def __init__(self) -> None:
        self.endpoint = RtspEndpoint(
            host="192.0.2.10",
            port=8554,
            path="/camera",
            uri="rtsp://192.0.2.10:8554/camera",
        )
        self._condition = threading.Condition()
        self.actions = []
        self.clients = 0
        self.frame = LatestFrame(1, TEST_JPEG, time.monotonic(), time.time(), 2, 1)

    def status(self) -> Mapping[str, object]:
        return {
            "connection_state": "streaming",
            "camera_ip": self.endpoint.host,
            "rtsp_url": self.endpoint.uri,
            "frame_count": 1,
            "measured_fps": 1.0,
            "last_frame_age_seconds": 0.1,
            "reconnect_count": 0,
            "mjpeg_clients": self.clients,
        }

    def _action(self, name: str) -> Mapping[str, object]:
        self.actions.append(name)
        return self.status()

    def start(self) -> Mapping[str, object]:
        return self._action("start")

    def stop(self) -> Mapping[str, object]:
        return self._action("stop")

    def reconnect(self) -> Mapping[str, object]:
        return self._action("reconnect")

    def wait_for_frame(self, after_sequence: int, timeout: float) -> Optional[LatestFrame]:
        if after_sequence < self.frame.sequence:
            return self.frame
        time.sleep(min(timeout, 0.01))
        return None

    def mjpeg_client_opened(self) -> None:
        self.clients += 1

    def mjpeg_client_closed(self) -> None:
        self.clients -= 1


class MonitorHostTests(unittest.TestCase):
    def setUp(self) -> None:
        self.controller = FakeController()
        self.server = BoundedThreadingHTTPServer(
            ("127.0.0.1", 0), DashboardHandler, self.controller, "test-token"
        )
        self.thread = threading.Thread(target=self.server.serve_forever, daemon=True)
        self.thread.start()
        self.port = self.server.server_address[1]

    def tearDown(self) -> None:
        self.server.shutdown()
        self.server.server_close()
        self.thread.join(timeout=2)

    def request(self, method: str, path: str, headers=None):
        connection = http.client.HTTPConnection("127.0.0.1", self.port, timeout=2)
        connection.request(method, path, headers=headers or {})
        response = connection.getresponse()
        body = response.read()
        status = response.status
        returned_headers = dict(response.getheaders())
        connection.close()
        return status, returned_headers, body

    def test_jpeg_dimensions_are_source_derived(self) -> None:
        self.assertEqual(validate_jpeg(TEST_JPEG), (2, 1))
        with self.assertRaises(Exception):
            validate_jpeg(b"not-a-jpeg")

    def test_dashboard_and_status_never_embed_credentials(self) -> None:
        status, headers, body = self.request("GET", "/")
        self.assertEqual(status, 200)
        self.assertIn(b"/stream.mjpg", body)
        self.assertIn(b"rtsp://192.0.2.10:8554/camera", body)
        self.assertNotIn(b"Authorization", body)
        self.assertIn("default-src 'none'", headers["Content-Security-Policy"])

        status, _, body = self.request("GET", "/api/status")
        self.assertEqual(status, 200)
        payload = json.loads(body)
        self.assertEqual(payload["camera_ip"], "192.0.2.10")
        self.assertIn("active_request_threads", payload["http"])

    def test_control_requires_token_and_dispatches_exact_action(self) -> None:
        status, _, _ = self.request("POST", "/api/reconnect")
        self.assertEqual(status, 403)
        status, _, _ = self.request(
            "POST", "/api/reconnect", {"X-Monitor-CSRF": "test-token"}
        )
        self.assertEqual(status, 200)
        self.assertEqual(self.controller.actions, ["reconnect"])

    def test_mjpeg_is_multipart_with_independent_jpeg(self) -> None:
        connection = http.client.HTTPConnection("127.0.0.1", self.port, timeout=2)
        connection.request("GET", "/stream.mjpg")
        response = connection.getresponse()
        self.assertEqual(response.status, 200)
        self.assertEqual(
            response.getheader("Content-Type"),
            "multipart/x-mixed-replace; boundary=frame",
        )
        self.assertEqual(response.fp.readline(), b"--frame\r\n")
        part_headers = {}
        while True:
            line = response.fp.readline()
            if line == b"\r\n":
                break
            name, value = line.decode("ascii").split(":", 1)
            part_headers[name.lower()] = value.strip()
        self.assertEqual(part_headers["content-type"], "image/jpeg")
        jpeg = response.fp.read(int(part_headers["content-length"]))
        self.assertEqual(jpeg, TEST_JPEG)
        self.assertEqual(response.fp.read(2), b"\r\n")
        connection.close()


if __name__ == "__main__":
    unittest.main()
