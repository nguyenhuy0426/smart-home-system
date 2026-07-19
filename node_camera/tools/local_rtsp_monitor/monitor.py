#!/usr/bin/env python3
"""Bounded localhost MJPEG monitor for the authenticated ESP32-CAM RTSP feed."""

from __future__ import annotations

import argparse
import datetime as dt
import hmac
import html
import ipaddress
import json
import os
import secrets
import signal
import socket
import sys
import threading
import time
from collections import deque
from dataclasses import dataclass
from http import HTTPStatus
from http.server import BaseHTTPRequestHandler, HTTPServer
from pathlib import Path
from socketserver import ThreadingMixIn
from typing import Callable, Mapping, Optional, Sequence, Tuple
from urllib.parse import urlsplit


TOOLS_DIRECTORY = Path(__file__).resolve().parent.parent
if str(TOOLS_DIRECTORY) not in sys.path:
    sys.path.insert(0, str(TOOLS_DIRECTORY))

from rtsp_decode_probe import (  # noqa: E402
    ProbeError,
    RtspControl,
    RtspEndpoint,
    _safe_text,
    load_gstreamer,
    parse_rtsp_url,
    prompt_auth_key,
    reserve_udp_pair,
    validate_describe,
    validate_options,
    validate_play,
    validate_setup,
    validate_teardown,
)


MAX_JPEG_BYTES = 1024 * 1024
FPS_WINDOW_SECONDS = 10.0
FPS_TIMESTAMPS_MAX = 256
MAX_HTTP_THREADS = 16
MAX_MJPEG_CLIENTS = 8
HTTP_WRITE_TIMEOUT_SECONDS = 3.0
MJPEG_BOUNDARY = "frame"
USER_AGENT = "node-camera-local-monitor/1.0"


class MonitorError(RuntimeError):
    """Expected runtime failure safe to expose through the local status API."""


@dataclass(frozen=True)
class LatestFrame:
    sequence: int
    jpeg: bytes
    received_monotonic: float
    received_wall: float
    width: int
    height: int


def _utc_text(timestamp: Optional[float]) -> Optional[str]:
    if timestamp is None:
        return None
    value = dt.datetime.fromtimestamp(timestamp, tz=dt.timezone.utc)
    return value.isoformat(timespec="milliseconds").replace("+00:00", "Z")


def validate_jpeg(payload: bytes) -> Tuple[int, int]:
    """Validate one bounded standalone JPEG and return its SOF dimensions."""

    if not 4 <= len(payload) <= MAX_JPEG_BYTES:
        raise MonitorError("depacketized JPEG size is outside the safety limit")
    if not payload.startswith(b"\xff\xd8") or not payload.endswith(b"\xff\xd9"):
        raise MonitorError("depacketized frame lacks standalone JPEG SOI/EOI markers")

    sof_markers = {
        0xC0,
        0xC1,
        0xC2,
        0xC3,
        0xC5,
        0xC6,
        0xC7,
        0xC9,
        0xCA,
        0xCB,
        0xCD,
        0xCE,
        0xCF,
    }
    position = 2
    while position < len(payload) - 1:
        if payload[position] != 0xFF:
            raise MonitorError("JPEG marker structure is malformed before scan data")
        while position < len(payload) and payload[position] == 0xFF:
            position += 1
        if position >= len(payload):
            break
        marker = payload[position]
        position += 1
        if marker == 0xDA:
            break
        if marker in {0x01, 0xD8, 0xD9} or 0xD0 <= marker <= 0xD7:
            continue
        if position + 2 > len(payload):
            raise MonitorError("JPEG segment length is truncated")
        segment_length = int.from_bytes(payload[position : position + 2], "big")
        if segment_length < 2:
            raise MonitorError("JPEG segment length is invalid")
        segment_start = position + 2
        segment_end = position + segment_length
        if segment_end > len(payload):
            raise MonitorError("JPEG segment exceeds the received frame")
        if marker in sof_markers:
            if segment_end - segment_start < 6:
                raise MonitorError("JPEG SOF segment is truncated")
            height = int.from_bytes(payload[segment_start + 1 : segment_start + 3], "big")
            width = int.from_bytes(payload[segment_start + 3 : segment_start + 5], "big")
            if (
                width <= 0
                or height <= 0
                or width > 8192
                or height > 8192
                or width * height > 16_777_216
            ):
                raise MonitorError("JPEG dimensions exceed the safety limit")
            return width, height
        position = segment_end
    raise MonitorError("JPEG has no supported start-of-frame dimensions")


class GstreamerJpegIngest:
    """Bounded UDP RTP/JPEG depay pipeline ending in a one-buffer appsink."""

    def __init__(
        self,
        Gst,
        Gio,
        rtp_socket: socket.socket,
        jitter_latency_ms: int,
        frame_callback: Callable[[bytes, int, int], None],
    ) -> None:
        self._Gst = Gst
        self._frame_callback = frame_callback
        self._pipeline = Gst.Pipeline.new("local-rtp-jpeg-ingest")
        if self._pipeline is None:
            raise MonitorError("could not create the GStreamer ingest pipeline")

        factories = ("udpsrc", "rtpjitterbuffer", "rtpjpegdepay", "jpegparse", "appsink")
        elements = []
        for index, factory in enumerate(factories):
            element = Gst.ElementFactory.make(factory, f"monitor-{index}-{factory}")
            if element is None:
                raise MonitorError(f"could not create GStreamer element {factory}")
            self._pipeline.add(element)
            elements.append(element)
        self._source, self._jitter, self._depay, self._jpegparse, self._appsink = elements

        duplicated_fd = os.dup(rtp_socket.fileno())
        try:
            self._gio_socket = Gio.Socket.new_from_fd(duplicated_fd)
        except Exception as exc:
            os.close(duplicated_fd)
            raise MonitorError(
                "could not pass the bound RTP socket to GStreamer: " + _safe_text(exc)
            ) from None

        self._source.set_property("socket", self._gio_socket)
        self._source.set_property("close-socket", True)
        self._source.set_property(
            "caps",
            Gst.Caps.from_string(
                "application/x-rtp,media=video,encoding-name=JPEG,clock-rate=90000,payload=26"
            ),
        )
        self._jitter.set_property("latency", jitter_latency_ms)
        self._jitter.set_property("drop-on-latency", True)
        self._depay.set_property("max-reorder", 32)
        self._jpegparse.set_property("disable-passthrough", True)
        self._appsink.set_property("emit-signals", True)
        self._appsink.set_property("sync", False)
        self._appsink.set_property("max-buffers", 1)
        self._appsink.set_property("max-bytes", MAX_JPEG_BYTES)
        self._appsink.set_property("drop", True)
        self._appsink.set_property("enable-last-sample", False)
        self._appsink.set_property("wait-on-eos", False)
        self._appsink.set_property(
            "caps", Gst.Caps.from_string("image/jpeg,parsed=(boolean)true")
        )
        self._appsink.connect("new-sample", self._on_new_sample)

        for upstream, downstream in zip(elements, elements[1:]):
            if not upstream.link(downstream):
                raise MonitorError(
                    f"could not link GStreamer {upstream.get_name()} to {downstream.get_name()}"
                )
        self._bus = self._pipeline.get_bus()
        self._warning_count = 0
        self._last_warning: Optional[str] = None

    @property
    def warning_count(self) -> int:
        return self._warning_count

    @property
    def last_warning(self) -> Optional[str]:
        return self._last_warning

    def _on_new_sample(self, sink):
        sample = sink.emit("pull-sample")
        if sample is None:
            return self._Gst.FlowReturn.ERROR
        buffer = sample.get_buffer()
        caps = sample.get_caps()
        if buffer is None or caps is None or caps.get_size() != 1:
            return self._Gst.FlowReturn.ERROR
        size = buffer.get_size()
        if not 4 <= size <= MAX_JPEG_BYTES:
            return self._Gst.FlowReturn.ERROR
        try:
            payload = buffer.extract_dup(0, size)
            width, height = validate_jpeg(payload)
            structure = caps.get_structure(0)
            caps_width_ok, caps_width = structure.get_int("width")
            caps_height_ok, caps_height = structure.get_int("height")
            if caps_width_ok and caps_width != width:
                raise MonitorError("GStreamer/JPEG width mismatch")
            if caps_height_ok and caps_height != height:
                raise MonitorError("GStreamer/JPEG height mismatch")
            self._frame_callback(payload, width, height)
        except Exception:
            return self._Gst.FlowReturn.ERROR
        return self._Gst.FlowReturn.OK

    def start(self) -> None:
        result = self._pipeline.set_state(self._Gst.State.PLAYING)
        if result == self._Gst.StateChangeReturn.FAILURE:
            raise MonitorError("GStreamer ingest pipeline rejected PLAYING state")
        result, current, pending = self._pipeline.get_state(0)
        if result == self._Gst.StateChangeReturn.FAILURE:
            raise MonitorError("GStreamer ingest pipeline failed during startup")
        if current != self._Gst.State.PLAYING and pending != self._Gst.State.PLAYING:
            raise MonitorError("GStreamer ingest pipeline did not begin PLAYING")
        self.poll_bus()

    def poll_bus(self) -> None:
        message_types = (
            self._Gst.MessageType.ERROR
            | self._Gst.MessageType.WARNING
            | self._Gst.MessageType.EOS
        )
        while True:
            message = self._bus.pop_filtered(message_types)
            if message is None:
                return
            source = message.src.get_name() if message.src is not None else "unknown"
            if message.type == self._Gst.MessageType.ERROR:
                error, debug = message.parse_error()
                detail = f"GStreamer error from {source}: {error.message}"
                if debug:
                    detail += f" ({_safe_text(debug, 200)})"
                raise MonitorError(detail)
            if message.type == self._Gst.MessageType.WARNING:
                warning, debug = message.parse_warning()
                detail = f"GStreamer warning from {source}: {warning.message}"
                if debug:
                    detail += f" ({_safe_text(debug, 200)})"
                self._warning_count += 1
                self._last_warning = _safe_text(detail)
            else:
                raise MonitorError("GStreamer ingest pipeline reached EOS unexpectedly")

    def stop(self) -> None:
        self._pipeline.set_state(self._Gst.State.NULL)
        result, _, _ = self._pipeline.get_state(2 * self._Gst.SECOND)
        if result == self._Gst.StateChangeReturn.FAILURE:
            raise MonitorError("GStreamer ingest pipeline failed to reach NULL state")


class IngestController:
    """Own exactly one RTSP session/pipeline and publish only its latest JPEG."""

    def __init__(
        self,
        endpoint: RtspEndpoint,
        auth_key: str,
        Gst,
        Gio,
        *,
        autostart: bool,
        connect_timeout: float,
        response_timeout: float,
        first_frame_timeout: float,
        frame_timeout: float,
        keepalive_interval: float,
        jitter_latency_ms: int,
        client_port_start: int,
    ) -> None:
        self.endpoint = endpoint
        self._auth_key = auth_key
        self._Gst = Gst
        self._Gio = Gio
        self._connect_timeout = connect_timeout
        self._response_timeout = response_timeout
        self._first_frame_timeout = first_frame_timeout
        self._frame_timeout = frame_timeout
        self._keepalive_interval = keepalive_interval
        self._jitter_latency_ms = jitter_latency_ms
        self._client_port_start = client_port_start

        self._condition = threading.Condition(threading.RLock())
        self._wake = threading.Event()
        self._session_stop: Optional[threading.Event] = None
        self._shutdown = False
        self._desired_running = autostart
        self._state = "starting" if autostart else "stopped"
        self._state_since = time.time()
        self._latest: Optional[LatestFrame] = None
        self._fps_timestamps: deque[float] = deque(maxlen=FPS_TIMESTAMPS_MAX)
        self._frame_count = 0
        self._session_frame_count = 0
        self._connection_attempts = 0
        self._reconnect_count = 0
        self._manual_reconnect_requests = 0
        self._sessions_started = 0
        self._keepalive_successes = 0
        self._teardown_attempts = 0
        self._teardown_successes = 0
        self._teardown_failures = 0
        self._active_pipelines = 0
        self._pipeline_high_water = 0
        self._gstreamer_warning_count = 0
        self._last_gstreamer_warning: Optional[str] = None
        self._last_error: Optional[str] = None
        self._last_error_wall: Optional[float] = None
        self._mjpeg_clients = 0
        self._mjpeg_clients_high_water = 0
        self._mjpeg_client_connections = 0
        self._mjpeg_client_disconnects = 0
        self._worker = threading.Thread(
            target=self._worker_loop,
            name="rtsp-ingest-owner",
            daemon=False,
        )
        self._worker.start()

    def _set_state(self, value: str) -> None:
        with self._condition:
            if self._state != value:
                self._state = value
                self._state_since = time.time()
                self._condition.notify_all()

    def _record_error(self, error: object) -> None:
        message = _safe_text(error)
        with self._condition:
            self._last_error = message
            self._last_error_wall = time.time()
            self._condition.notify_all()

    def _record_frame(self, payload: bytes, width: int, height: int) -> None:
        now = time.monotonic()
        wall = time.time()
        with self._condition:
            self._frame_count += 1
            self._session_frame_count += 1
            self._latest = LatestFrame(
                sequence=self._frame_count,
                jpeg=payload,
                received_monotonic=now,
                received_wall=wall,
                width=width,
                height=height,
            )
            self._fps_timestamps.append(now)
            self._state = "streaming"
            self._state_since = wall
            self._condition.notify_all()

    def _pipeline_opened(self) -> None:
        with self._condition:
            if self._active_pipelines != 0:
                raise MonitorError("single-ingest invariant violated")
            self._active_pipelines = 1
            self._pipeline_high_water = max(
                self._pipeline_high_water, self._active_pipelines
            )

    def _pipeline_closed(self) -> None:
        with self._condition:
            self._active_pipelines = 0
            self._condition.notify_all()

    def _run_session(self, stop_event: threading.Event) -> int:
        control: Optional[RtspControl] = None
        rtp_socket: Optional[socket.socket] = None
        rtcp_socket: Optional[socket.socket] = None
        pipeline: Optional[GstreamerJpegIngest] = None
        session_id: Optional[str] = None
        session_error: Optional[Exception] = None
        cleanup_errors = []
        play_started = False
        pipeline_open = False

        with self._condition:
            baseline_frames = self._frame_count
            self._session_frame_count = 0
        try:
            self._set_state("connecting")
            control = RtspControl.connect(
                self.endpoint, self._connect_timeout, self._response_timeout
            )
            response = control.request("OPTIONS", self.endpoint.uri, self._auth_key)
            validate_options(response)

            response = control.request(
                "DESCRIBE",
                self.endpoint.uri,
                self._auth_key,
                {"Accept": "application/sdp"},
            )
            track_uri = validate_describe(response, self.endpoint)

            rtp_socket, rtcp_socket, rtp_port, rtcp_port = reserve_udp_pair(
                self._client_port_start
            )
            pipeline = GstreamerJpegIngest(
                self._Gst,
                self._Gio,
                rtp_socket,
                self._jitter_latency_ms,
                self._record_frame,
            )
            self._pipeline_opened()
            pipeline_open = True
            pipeline.start()

            response = control.request(
                "SETUP",
                track_uri,
                self._auth_key,
                {"Transport": f"RTP/AVP;unicast;client_port={rtp_port}-{rtcp_port}"},
            )
            session_id = validate_setup(response, rtp_port, rtcp_port)
            response = control.request(
                "PLAY", self.endpoint.uri, self._auth_key, {"Session": session_id}
            )
            validate_play(response, session_id)
            play_started = True
            with self._condition:
                self._sessions_started += 1
            self._set_state("awaiting_frame")

            started_at = time.monotonic()
            first_frame_deadline = started_at + self._first_frame_timeout
            next_keepalive = started_at + self._keepalive_interval
            while not stop_event.wait(0.05):
                pipeline.poll_bus()
                now = time.monotonic()
                with self._condition:
                    latest = self._latest
                    current_frames = self._frame_count
                if current_frames == baseline_frames and now >= first_frame_deadline:
                    raise MonitorError(
                        f"no real JPEG reached appsink within {self._first_frame_timeout:.1f} seconds"
                    )
                if (
                    current_frames > baseline_frames
                    and latest is not None
                    and now - latest.received_monotonic > self._frame_timeout
                ):
                    raise MonitorError(
                        f"no new real JPEG arrived for {self._frame_timeout:.1f} seconds"
                    )
                if now >= next_keepalive:
                    response = control.request(
                        "OPTIONS",
                        self.endpoint.uri,
                        self._auth_key,
                        {"Session": session_id},
                    )
                    validate_options(response)
                    with self._condition:
                        self._keepalive_successes += 1
                    next_keepalive = time.monotonic() + self._keepalive_interval
        except (ProbeError, MonitorError, OSError, ValueError) as exc:
            session_error = exc
        except Exception as exc:
            session_error = MonitorError(
                f"unexpected {type(exc).__name__}: {_safe_text(exc)}"
            )
        finally:
            if control is not None and session_id is not None:
                with self._condition:
                    self._teardown_attempts += 1
                try:
                    response = control.request(
                        "TEARDOWN",
                        self.endpoint.uri,
                        self._auth_key,
                        {"Session": session_id},
                    )
                    validate_teardown(response)
                    with self._condition:
                        self._teardown_successes += 1
                except Exception as exc:
                    with self._condition:
                        self._teardown_failures += 1
                    cleanup_errors.append(f"TEARDOWN failed: {_safe_text(exc)}")
            if pipeline is not None:
                try:
                    pipeline.stop()
                    with self._condition:
                        self._gstreamer_warning_count += pipeline.warning_count
                        if pipeline.last_warning is not None:
                            self._last_gstreamer_warning = pipeline.last_warning
                except Exception as exc:
                    cleanup_errors.append(
                        f"GStreamer shutdown failed: {_safe_text(exc)}"
                    )
            if pipeline_open:
                self._pipeline_closed()
            if control is not None:
                control.close()
            if rtp_socket is not None:
                rtp_socket.close()
            if rtcp_socket is not None:
                rtcp_socket.close()

        if session_error is not None:
            raise MonitorError(_safe_text(session_error))
        if cleanup_errors and play_started:
            raise MonitorError(cleanup_errors[0])
        with self._condition:
            return self._frame_count - baseline_frames

    def _worker_loop(self) -> None:
        backoff = 1.0
        while True:
            with self._condition:
                shutdown = self._shutdown
                desired = self._desired_running
            if shutdown:
                break
            if not desired:
                self._set_state("stopped")
                self._wake.wait()
                self._wake.clear()
                continue

            stop_event = threading.Event()
            with self._condition:
                self._session_stop = stop_event
                self._connection_attempts += 1
                if self._connection_attempts > 1:
                    self._reconnect_count += 1
            frames = 0
            try:
                frames = self._run_session(stop_event)
            except MonitorError as exc:
                self._record_error(exc)
            finally:
                with self._condition:
                    if self._session_stop is stop_event:
                        self._session_stop = None

            with self._condition:
                shutdown = self._shutdown
                desired = self._desired_running
            if shutdown:
                break
            if not desired:
                self._set_state("stopped")
                backoff = 1.0
                continue
            if frames > 0:
                backoff = 1.0
            self._set_state("reconnect_backoff")
            interrupted = self._wake.wait(backoff)
            self._wake.clear()
            if not interrupted:
                backoff = min(backoff * 2.0, 30.0)

        self._set_state("closed")

    def start(self) -> Mapping[str, object]:
        with self._condition:
            if self._shutdown:
                raise MonitorError("monitor is shutting down")
            self._desired_running = True
            if self._state in {"stopped", "closed"}:
                self._state = "starting"
                self._state_since = time.time()
        self._wake.set()
        return self.status()

    def stop(self) -> Mapping[str, object]:
        with self._condition:
            self._desired_running = False
            session_stop = self._session_stop
            if session_stop is not None:
                self._state = "stopping"
                self._state_since = time.time()
                session_stop.set()
            self._condition.notify_all()
        self._wake.set()
        return self.status()

    def reconnect(self) -> Mapping[str, object]:
        with self._condition:
            if self._shutdown:
                raise MonitorError("monitor is shutting down")
            self._manual_reconnect_requests += 1
            self._desired_running = True
            session_stop = self._session_stop
            self._state = "reconnecting"
            self._state_since = time.time()
            if session_stop is not None:
                session_stop.set()
            self._condition.notify_all()
        self._wake.set()
        return self.status()

    def wait_for_frame(
        self, after_sequence: int, timeout: float
    ) -> Optional[LatestFrame]:
        deadline = time.monotonic() + timeout
        with self._condition:
            while True:
                if self._latest is not None and self._latest.sequence > after_sequence:
                    return self._latest
                if self._shutdown:
                    return None
                remaining = deadline - time.monotonic()
                if remaining <= 0:
                    return None
                self._condition.wait(remaining)

    def mjpeg_client_opened(self) -> None:
        with self._condition:
            self._mjpeg_clients += 1
            self._mjpeg_client_connections += 1
            self._mjpeg_clients_high_water = max(
                self._mjpeg_clients_high_water, self._mjpeg_clients
            )

    def mjpeg_client_closed(self) -> None:
        with self._condition:
            self._mjpeg_clients = max(0, self._mjpeg_clients - 1)
            self._mjpeg_client_disconnects += 1

    def status(self) -> Mapping[str, object]:
        now = time.monotonic()
        with self._condition:
            recent = [
                stamp
                for stamp in self._fps_timestamps
                if now - stamp <= FPS_WINDOW_SECONDS
            ]
            fps = (
                (len(recent) - 1) / (recent[-1] - recent[0])
                if len(recent) > 1 and recent[-1] > recent[0]
                else 0.0
            )
            latest = self._latest
            last_age = (
                max(0.0, now - latest.received_monotonic)
                if latest is not None
                else None
            )
            return {
                "connection_state": self._state,
                "state_since_utc": _utc_text(self._state_since),
                "desired_running": self._desired_running,
                "camera_ip": self.endpoint.host,
                "rtsp_url": self.endpoint.uri,
                "frame_count": self._frame_count,
                "session_frame_count": self._session_frame_count,
                "measured_fps": round(fps, 3),
                "last_frame_age_seconds": (
                    round(last_age, 3) if last_age is not None else None
                ),
                "last_frame_utc": (
                    _utc_text(latest.received_wall) if latest is not None else None
                ),
                "last_frame_bytes": len(latest.jpeg) if latest is not None else 0,
                "frame_width": latest.width if latest is not None else None,
                "frame_height": latest.height if latest is not None else None,
                "latest_frame_slots": 1 if latest is not None else 0,
                "latest_frame_storage_bytes": (
                    len(latest.jpeg) if latest is not None else 0
                ),
                "connection_attempts": self._connection_attempts,
                "reconnect_count": self._reconnect_count,
                "manual_reconnect_requests": self._manual_reconnect_requests,
                "rtsp_sessions_started": self._sessions_started,
                "keepalive_successes": self._keepalive_successes,
                "teardown_attempts": self._teardown_attempts,
                "teardown_successes": self._teardown_successes,
                "teardown_failures": self._teardown_failures,
                "active_ingest_pipelines": self._active_pipelines,
                "ingest_pipeline_high_water": self._pipeline_high_water,
                "ingest_thread_alive": self._worker.is_alive(),
                "gstreamer_warning_count": self._gstreamer_warning_count,
                "last_gstreamer_warning": self._last_gstreamer_warning,
                "last_error": self._last_error,
                "last_error_utc": _utc_text(self._last_error_wall),
                "mjpeg_clients": self._mjpeg_clients,
                "mjpeg_clients_high_water": self._mjpeg_clients_high_water,
                "mjpeg_client_connections": self._mjpeg_client_connections,
                "mjpeg_client_disconnects": self._mjpeg_client_disconnects,
                "bounds": {
                    "latest_frame_slots": 1,
                    "max_jpeg_bytes": MAX_JPEG_BYTES,
                    "appsink_buffers": 1,
                    "max_mjpeg_clients": MAX_MJPEG_CLIENTS,
                    "max_http_threads": MAX_HTTP_THREADS,
                },
            }

    def close(self) -> None:
        with self._condition:
            self._shutdown = True
            self._desired_running = False
            if self._session_stop is not None:
                self._session_stop.set()
            self._condition.notify_all()
        self._wake.set()
        self._worker.join(timeout=12.0)
        if self._worker.is_alive():
            raise MonitorError("RTSP ingest owner did not stop within 12 seconds")
        self._auth_key = ""


class BoundedThreadingHTTPServer(ThreadingMixIn, HTTPServer):
    daemon_threads = False
    block_on_close = True
    allow_reuse_address = True
    request_queue_size = MAX_HTTP_THREADS

    def __init__(
        self,
        server_address,
        handler_class,
        controller: IngestController,
        csrf_token: str,
    ) -> None:
        self.controller = controller
        self.csrf_token = csrf_token
        self.closing = threading.Event()
        self._request_slots = threading.BoundedSemaphore(MAX_HTTP_THREADS)
        self._stream_slots = threading.BoundedSemaphore(MAX_MJPEG_CLIENTS)
        self._stats_lock = threading.Lock()
        self._active_requests = 0
        self._request_high_water = 0
        self._rejected_requests = 0
        super().__init__(server_address, handler_class)

    def process_request(self, request, client_address) -> None:
        if not self._request_slots.acquire(blocking=False):
            with self._stats_lock:
                self._rejected_requests += 1
            try:
                request.sendall(
                    b"HTTP/1.1 503 Service Unavailable\r\nConnection: close\r\n"
                    b"Content-Length: 0\r\n\r\n"
                )
            except OSError:
                pass
            self.shutdown_request(request)
            return
        with self._stats_lock:
            self._active_requests += 1
            self._request_high_water = max(
                self._request_high_water, self._active_requests
            )
        thread = threading.Thread(
            target=self._bounded_process_request,
            args=(request, client_address),
            name="local-monitor-http",
            daemon=False,
        )
        thread.start()
        self._threads.append(thread)

    def _bounded_process_request(self, request, client_address) -> None:
        try:
            self.process_request_thread(request, client_address)
        finally:
            with self._stats_lock:
                self._active_requests = max(0, self._active_requests - 1)
            self._request_slots.release()

    def acquire_stream_slot(self) -> bool:
        return self._stream_slots.acquire(blocking=False)

    def release_stream_slot(self) -> None:
        self._stream_slots.release()

    def runtime_stats(self) -> Mapping[str, int]:
        with self._stats_lock:
            return {
                "active_request_threads": self._active_requests,
                "request_thread_high_water": self._request_high_water,
                "rejected_requests": self._rejected_requests,
            }

    def server_close(self) -> None:
        self.closing.set()
        with self.controller._condition:
            self.controller._condition.notify_all()
        super().server_close()


class DashboardHandler(BaseHTTPRequestHandler):
    server: BoundedThreadingHTTPServer
    protocol_version = "HTTP/1.1"
    server_version = "NodeCameraLocalMonitor/1.0"
    sys_version = ""

    def log_message(self, _format: str, *args) -> None:
        return

    def _send_security_headers(self, *, content_type: str, length: int) -> None:
        self.send_header("Content-Type", content_type)
        self.send_header("Content-Length", str(length))
        self.send_header("Cache-Control", "no-store, no-cache, must-revalidate")
        self.send_header("Pragma", "no-cache")
        self.send_header("X-Content-Type-Options", "nosniff")
        self.send_header("Referrer-Policy", "no-referrer")
        self.send_header("Cross-Origin-Resource-Policy", "same-origin")

    def _send_json(self, status: int, payload: Mapping[str, object]) -> None:
        body = json.dumps(payload, separators=(",", ":"), sort_keys=True).encode("utf-8")
        self.send_response(status)
        self._send_security_headers(
            content_type="application/json; charset=utf-8", length=len(body)
        )
        self.end_headers()
        self.wfile.write(body)

    def _exact_path(self) -> Optional[str]:
        try:
            parts = urlsplit(self.path)
        except ValueError:
            return None
        if parts.scheme or parts.netloc or parts.query or parts.fragment:
            return None
        return parts.path

    def do_GET(self) -> None:
        path = self._exact_path()
        if path == "/":
            self._serve_dashboard()
        elif path == "/api/status":
            payload = dict(self.server.controller.status())
            payload["http"] = self.server.runtime_stats()
            self._send_json(HTTPStatus.OK, payload)
        elif path == "/stream.mjpg":
            self._serve_mjpeg()
        else:
            self._send_json(HTTPStatus.NOT_FOUND, {"error": "not found"})

    def do_POST(self) -> None:
        path = self._exact_path()
        if path not in {"/api/start", "/api/stop", "/api/reconnect"}:
            self._send_json(HTTPStatus.NOT_FOUND, {"error": "not found"})
            return
        if self.headers.get("Transfer-Encoding") is not None:
            self._send_json(HTTPStatus.BAD_REQUEST, {"error": "request body forbidden"})
            return
        content_length = self.headers.get("Content-Length", "0")
        if not content_length.isdigit() or int(content_length, 10) != 0:
            self._send_json(HTTPStatus.BAD_REQUEST, {"error": "request body forbidden"})
            return
        supplied = self.headers.get("X-Monitor-CSRF", "")
        if not hmac.compare_digest(supplied, self.server.csrf_token):
            self._send_json(HTTPStatus.FORBIDDEN, {"error": "invalid control token"})
            return
        try:
            if path == "/api/start":
                payload = self.server.controller.start()
            elif path == "/api/stop":
                payload = self.server.controller.stop()
            else:
                payload = self.server.controller.reconnect()
            self._send_json(HTTPStatus.OK, payload)
        except MonitorError as exc:
            self._send_json(
                HTTPStatus.CONFLICT, {"error": _safe_text(exc)}
            )

    def _serve_dashboard(self) -> None:
        nonce = secrets.token_urlsafe(18)
        endpoint = self.server.controller.endpoint
        body = dashboard_html(endpoint, self.server.csrf_token, nonce).encode("utf-8")
        self.send_response(HTTPStatus.OK)
        self._send_security_headers(
            content_type="text/html; charset=utf-8", length=len(body)
        )
        self.send_header(
            "Content-Security-Policy",
            "default-src 'none'; img-src 'self'; connect-src 'self'; "
            f"style-src 'nonce-{nonce}'; script-src 'nonce-{nonce}'; base-uri 'none'; "
            "frame-ancestors 'none'; form-action 'none'",
        )
        self.end_headers()
        self.wfile.write(body)

    def _serve_mjpeg(self) -> None:
        if not self.server.acquire_stream_slot():
            self._send_json(
                HTTPStatus.SERVICE_UNAVAILABLE,
                {"error": "MJPEG client limit reached"},
            )
            return
        self.server.controller.mjpeg_client_opened()
        last_sequence = -1
        try:
            self.connection.settimeout(HTTP_WRITE_TIMEOUT_SECONDS)
            self.send_response(HTTPStatus.OK)
            self.send_header(
                "Content-Type",
                f"multipart/x-mixed-replace; boundary={MJPEG_BOUNDARY}",
            )
            self.send_header("Cache-Control", "no-store, no-cache, must-revalidate")
            self.send_header("Pragma", "no-cache")
            self.send_header("Connection", "close")
            self.send_header("X-Content-Type-Options", "nosniff")
            self.end_headers()
            while not self.server.closing.is_set():
                frame = self.server.controller.wait_for_frame(last_sequence, 1.0)
                if frame is None:
                    continue
                header = (
                    f"--{MJPEG_BOUNDARY}\r\n"
                    "Content-Type: image/jpeg\r\n"
                    f"Content-Length: {len(frame.jpeg)}\r\n"
                    f"X-Frame-Sequence: {frame.sequence}\r\n\r\n"
                ).encode("ascii")
                self.wfile.write(header)
                self.wfile.write(frame.jpeg)
                self.wfile.write(b"\r\n")
                self.wfile.flush()
                last_sequence = frame.sequence
        except (BrokenPipeError, ConnectionResetError, socket.timeout, OSError):
            pass
        finally:
            self.close_connection = True
            self.server.controller.mjpeg_client_closed()
            self.server.release_stream_slot()


def dashboard_html(endpoint: RtspEndpoint, csrf_token: str, nonce: str) -> str:
    safe_ip = html.escape(endpoint.host)
    safe_url = html.escape(endpoint.uri)
    token_json = json.dumps(csrf_token)
    return f"""<!doctype html>
<html lang="en">
<head>
  <meta charset="utf-8">
  <meta name="viewport" content="width=device-width, initial-scale=1">
  <title>Camera Relay / {safe_ip}</title>
  <style nonce="{nonce}">
    :root {{ color-scheme: dark; --ink:#eef0ec; --muted:#929995; --line:#303633;
      --panel:#151917; --panel-2:#1b201d; --lime:#b8f34a; --amber:#f4b860;
      --red:#ff756d; --bg:#0c0f0d; --mono:"IBM Plex Mono","SFMono-Regular",Consolas,monospace;
      --sans:Inter,"Segoe UI",Arial,sans-serif; }}
    * {{ box-sizing:border-box; }} body {{ margin:0; min-width:320px; background:var(--bg);
      color:var(--ink); font-family:var(--sans); letter-spacing:-.01em; }}
    button {{ font:inherit; }} .shell {{ width:min(1480px,100%); margin:0 auto; padding:24px; }}
    .topline {{ display:flex; align-items:flex-start; justify-content:space-between; gap:24px;
      border-top:1px solid var(--line); padding-top:16px; margin-bottom:48px; }}
    .eyebrow,.label,.meta-key {{ font:600 11px/1.2 var(--mono); letter-spacing:.14em;
      text-transform:uppercase; color:var(--muted); }} h1 {{ margin:7px 0 0; font-size:clamp(30px,4vw,58px);
      line-height:.96; font-weight:620; letter-spacing:-.055em; }} .state {{ display:flex; align-items:center;
      gap:10px; font:600 12px/1 var(--mono); text-transform:uppercase; letter-spacing:.08em; }}
    .dot {{ width:9px; height:9px; border-radius:50%; background:var(--amber); box-shadow:0 0 0 4px #f4b86018; }}
    .state[data-state="streaming"] .dot {{ background:var(--lime); box-shadow:0 0 0 4px #b8f34a18; }}
    .state[data-state="stopped"] .dot,.state[data-state="closed"] .dot {{ background:var(--muted); box-shadow:none; }}
    .layout {{ display:grid; grid-template-columns:minmax(0,1.75fr) minmax(310px,.65fr); gap:1px;
      background:var(--line); border:1px solid var(--line); }} .panel {{ background:var(--panel); }}
    .viewer {{ min-width:0; }} .viewer-head {{ display:flex; align-items:center; justify-content:space-between;
      padding:16px 18px; border-bottom:1px solid var(--line); }} .viewer-head .url {{ max-width:68%;
      overflow:hidden; white-space:nowrap; text-overflow:ellipsis; color:var(--muted); font:12px/1.4 var(--mono); }}
    .viewport {{ position:relative; min-height:420px; aspect-ratio:4/3; background:#050706; overflow:hidden; }}
    .viewport img {{ width:100%; height:100%; display:block; object-fit:contain; image-rendering:auto; }}
    .reticle {{ pointer-events:none; position:absolute; inset:18px; border:1px solid #eef0ec1f; }}
    .reticle::before,.reticle::after {{ content:""; position:absolute; background:#eef0ec38; }}
    .reticle::before {{ left:50%; top:-7px; width:1px; height:13px; }} .reticle::after {{ top:50%; left:-7px; height:1px; width:13px; }}
    .frame-note {{ position:absolute; left:20px; bottom:18px; padding:7px 9px; background:#090c0acc;
      border:1px solid #ffffff1a; color:var(--muted); font:11px/1 var(--mono); }}
    aside {{ padding:22px; display:flex; flex-direction:column; gap:24px; }} .metric-grid {{ display:grid;
      grid-template-columns:1fr 1fr; border-top:1px solid var(--line); border-left:1px solid var(--line); }}
    .metric {{ min-height:112px; padding:14px; border-right:1px solid var(--line); border-bottom:1px solid var(--line); }}
    .metric strong {{ display:block; margin-top:20px; font:500 clamp(26px,3vw,42px)/1 var(--mono); letter-spacing:-.07em; }}
    .metric small {{ display:block; margin-top:8px; color:var(--muted); font:11px/1.2 var(--mono); }}
    .controls {{ display:grid; grid-template-columns:1fr 1fr 1fr; gap:8px; }} .control {{ cursor:pointer;
      border:1px solid var(--line); color:var(--ink); background:var(--panel-2); padding:12px 8px;
      font:600 11px/1 var(--mono); text-transform:uppercase; letter-spacing:.08em; }}
    .control:hover {{ border-color:#66706b; }} .control:focus-visible {{ outline:2px solid var(--lime); outline-offset:2px; }}
    .control.stop {{ color:#ffb0aa; }} .detail-list {{ margin:0; border-top:1px solid var(--line); }}
    .detail {{ display:grid; grid-template-columns:132px minmax(0,1fr); gap:12px; padding:11px 0;
      border-bottom:1px solid var(--line); }} .detail dd {{ margin:0; text-align:right; overflow-wrap:anywhere;
      font:12px/1.35 var(--mono); }} .error {{ min-height:72px; padding:13px; background:#1d1715;
      border-left:3px solid var(--red); color:#ffb6b0; font:12px/1.5 var(--mono); overflow-wrap:anywhere; }}
    .error-label {{ margin-bottom:8px; }}
    footer {{ display:flex; justify-content:space-between; gap:20px; padding-top:16px; color:var(--muted);
      font:11px/1.45 var(--mono); }} @media (max-width:900px) {{ .shell {{ padding:14px; }} .topline {{ margin-bottom:24px; }}
      .layout {{ grid-template-columns:1fr; }} .viewport {{ min-height:260px; }} aside {{ padding:18px; }} }}
  </style>
</head>
<body>
  <main class="shell">
    <header class="topline">
      <div><div class="eyebrow">Localhost / Shared ingest</div><h1>Camera relay<br>{safe_ip}</h1></div>
      <div class="state" id="state" data-state="starting"><span class="dot"></span><span id="stateText">starting</span></div>
    </header>
    <section class="layout" aria-label="Camera monitor">
      <div class="panel viewer">
        <div class="viewer-head"><span class="label">Live MJPEG</span><span class="url" title="{safe_url}">{safe_url}</span></div>
        <div class="viewport"><img id="stream" src="/stream.mjpg" alt="Live ESP32-CAM view">
          <div class="reticle"></div><div class="frame-note" id="frameNote">Awaiting first real JPEG…</div></div>
      </div>
      <aside class="panel">
        <div class="metric-grid">
          <div class="metric"><span class="label">Measured FPS</span><strong id="fps">—</strong><small>10 s receive window</small></div>
          <div class="metric"><span class="label">Frames</span><strong id="frames">0</strong><small>shared ingest total</small></div>
          <div class="metric"><span class="label">Frame age</span><strong id="age">—</strong><small>seconds</small></div>
          <div class="metric"><span class="label">Reconnects</span><strong id="reconnects">0</strong><small>attempts after first</small></div>
        </div>
        <div class="controls" aria-label="RTSP controls"><button class="control" data-action="start">Start</button>
          <button class="control stop" data-action="stop">Stop</button><button class="control" data-action="reconnect">Reconnect</button></div>
        <dl class="detail-list">
          <div class="detail"><dt class="meta-key">Resolution</dt><dd id="resolution">—</dd></div>
          <div class="detail"><dt class="meta-key">JPEG bytes</dt><dd id="bytes">—</dd></div>
          <div class="detail"><dt class="meta-key">RTSP sessions</dt><dd id="sessions">0</dd></div>
          <div class="detail"><dt class="meta-key">Pipelines</dt><dd id="pipelines">0 / max 0</dd></div>
          <div class="detail"><dt class="meta-key">MJPEG clients</dt><dd id="clients">0</dd></div>
          <div class="detail"><dt class="meta-key">Last frame UTC</dt><dd id="lastFrame">—</dd></div>
        </dl>
        <div><div class="label error-label">Last real error</div><div class="error" id="error" aria-live="polite">None</div></div>
      </aside>
    </section>
    <footer><span>RTSP is consumed once by the Linux relay. Browsers receive multipart JPEG only.</span>
      <span id="updated">Status pending</span></footer>
  </main>
  <script nonce="{nonce}">
    const csrfToken = {token_json};
    const $ = (id) => document.getElementById(id);
    const number = (value, digits=0) => value === null || value === undefined ? "—" : Number(value).toFixed(digits);
    function render(s) {{
      $("state").dataset.state = s.connection_state; $("stateText").textContent = s.connection_state.replaceAll("_", " ");
      $("fps").textContent = s.frame_count ? number(s.measured_fps, 2) : "—"; $("frames").textContent = s.frame_count.toLocaleString();
      $("age").textContent = number(s.last_frame_age_seconds, 1); $("reconnects").textContent = s.reconnect_count.toLocaleString();
      $("resolution").textContent = s.frame_width ? `${{s.frame_width}} × ${{s.frame_height}}` : "—";
      $("bytes").textContent = s.last_frame_bytes ? s.last_frame_bytes.toLocaleString() : "—";
      $("sessions").textContent = s.rtsp_sessions_started.toLocaleString();
      $("pipelines").textContent = `${{s.active_ingest_pipelines}} / max ${{s.ingest_pipeline_high_water}}`;
      $("clients").textContent = `${{s.mjpeg_clients}} / max ${{s.mjpeg_clients_high_water}}`;
      $("lastFrame").textContent = s.last_frame_utc || "—"; $("error").textContent = s.last_error || "None";
      $("frameNote").textContent = s.frame_count ? `FRAME ${{s.frame_count}} · ${{s.frame_width}}×${{s.frame_height}} · ${{s.last_frame_bytes.toLocaleString()}} B` : "Awaiting first real JPEG…";
      $("updated").textContent = `Updated ${{new Date().toLocaleTimeString()}}`;
    }}
    async function refresh() {{ try {{ const response = await fetch("/api/status", {{cache:"no-store"}}); if (!response.ok) throw new Error(`HTTP ${{response.status}}`); render(await response.json()); }} catch (error) {{ $("error").textContent = `Status request failed: ${{error.message}}`; }} }}
    async function control(action) {{ document.querySelectorAll("button").forEach((b) => b.disabled = true); try {{ const response = await fetch(`/api/${{action}}`, {{method:"POST", headers:{{"X-Monitor-CSRF":csrfToken}}}}); const data = await response.json(); if (!response.ok) throw new Error(data.error || `HTTP ${{response.status}}`); render(data); }} catch (error) {{ $("error").textContent = `Control failed: ${{error.message}}`; }} finally {{ document.querySelectorAll("button").forEach((b) => b.disabled = false); }} }}
    document.querySelectorAll("[data-action]").forEach((button) => button.addEventListener("click", () => control(button.dataset.action)));
    $("stream").addEventListener("error", () => {{ $("frameNote").textContent = "MJPEG connection unavailable"; }});
    refresh(); setInterval(refresh, 1000);
  </script>
</body>
</html>"""


def _bounded_float(name: str, minimum: float, maximum: float):
    def parse(value: str) -> float:
        try:
            result = float(value)
        except ValueError:
            raise argparse.ArgumentTypeError(f"{name} must be a number") from None
        if not minimum <= result <= maximum:
            raise argparse.ArgumentTypeError(
                f"{name} must be in the range {minimum}..{maximum}"
            )
        return result

    return parse


def _bounded_int(name: str, minimum: int, maximum: int):
    def parse(value: str) -> int:
        try:
            result = int(value, 10)
        except ValueError:
            raise argparse.ArgumentTypeError(f"{name} must be a decimal integer") from None
        if not minimum <= result <= maximum:
            raise argparse.ArgumentTypeError(
                f"{name} must be in the range {minimum}..{maximum}"
            )
        return result

    return parse


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        description="Relay one authenticated ESP32-CAM RTSP/RTP-JPEG session to localhost MJPEG.",
        formatter_class=argparse.ArgumentDefaultsHelpFormatter,
    )
    parser.add_argument("--url", required=True, help="sanitized IPv4 RTSP URL")
    parser.add_argument("--host", default="127.0.0.1", help="loopback HTTP bind address")
    parser.add_argument(
        "--port", type=_bounded_int("port", 1024, 65535), default=8088
    )
    parser.add_argument("--no-autostart", action="store_true")
    parser.add_argument(
        "--connect-timeout",
        type=_bounded_float("connect-timeout", 0.25, 30.0),
        default=5.0,
    )
    parser.add_argument(
        "--response-timeout",
        type=_bounded_float("response-timeout", 0.25, 30.0),
        default=5.0,
    )
    parser.add_argument(
        "--first-frame-timeout",
        type=_bounded_float("first-frame-timeout", 1.0, 60.0),
        default=10.0,
    )
    parser.add_argument(
        "--frame-timeout",
        type=_bounded_float("frame-timeout", 1.0, 60.0),
        default=5.0,
    )
    parser.add_argument(
        "--keepalive-interval",
        type=_bounded_float("keepalive-interval", 1.0, 25.0),
        default=5.0,
    )
    parser.add_argument(
        "--jitter-latency-ms",
        type=_bounded_int("jitter-latency-ms", 0, 2000),
        default=100,
    )
    parser.add_argument(
        "--client-port-start",
        type=_bounded_int("client-port-start", 1024, 65334),
        default=50000,
    )
    return parser


def main(argv: Optional[Sequence[str]] = None) -> int:
    parser = build_parser()
    args = parser.parse_args(argv)
    try:
        bind_address = ipaddress.ip_address(args.host)
    except ValueError:
        parser.error("--host must be a loopback IP literal")
    if not bind_address.is_loopback:
        parser.error("--host must be a loopback address")
    if args.client_port_start % 2 != 0:
        parser.error("--client-port-start must be even")
    try:
        endpoint = parse_rtsp_url(args.url)
        Gst, Gio = load_gstreamer()
        if Gst.ElementFactory.find("jpegparse") is None:
            raise MonitorError("missing required GStreamer element: jpegparse")
        auth_key = prompt_auth_key()
    except (ProbeError, MonitorError) as exc:
        print(f"startup failed: {_safe_text(exc)}", file=sys.stderr)
        return 1

    controller: Optional[IngestController] = None
    server: Optional[BoundedThreadingHTTPServer] = None
    try:
        controller = IngestController(
            endpoint,
            auth_key,
            Gst,
            Gio,
            autostart=not args.no_autostart,
            connect_timeout=args.connect_timeout,
            response_timeout=args.response_timeout,
            first_frame_timeout=args.first_frame_timeout,
            frame_timeout=args.frame_timeout,
            keepalive_interval=args.keepalive_interval,
            jitter_latency_ms=args.jitter_latency_ms,
            client_port_start=args.client_port_start,
        )
        auth_key = ""
        server = BoundedThreadingHTTPServer(
            (str(bind_address), args.port),
            DashboardHandler,
            controller,
            secrets.token_urlsafe(32),
        )

        def request_shutdown(_signum, _frame) -> None:
            if server is not None:
                threading.Thread(
                    target=server.shutdown,
                    name="local-monitor-shutdown",
                    daemon=True,
                ).start()

        signal.signal(signal.SIGTERM, request_shutdown)
        signal.signal(signal.SIGINT, request_shutdown)
        print(f"dashboard=http://{bind_address}:{args.port}/", flush=True)
        print(f"camera_ip={endpoint.host}", flush=True)
        print(f"rtsp_url={endpoint.uri}", flush=True)
        print("authentication=memory_only_no_echo", flush=True)
        server.serve_forever(poll_interval=0.2)
        return 0
    except OSError as exc:
        print(f"server failed: {_safe_text(exc)}", file=sys.stderr)
        return 1
    finally:
        auth_key = ""
        if controller is not None:
            try:
                controller.close()
            except MonitorError as exc:
                print(f"shutdown warning: {_safe_text(exc)}", file=sys.stderr)
        if server is not None:
            server.server_close()


if __name__ == "__main__":
    sys.exit(main())
