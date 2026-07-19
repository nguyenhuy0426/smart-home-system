#!/usr/bin/env python3
"""Authenticated RTSP/RTP-JPEG decode probe for the node-camera firmware.

The RTSP control connection is implemented here so the firmware's Bearer
authorization can be supplied without putting the key in argv, an environment
variable, a file, or a GStreamer URI. RTP stays on UDP and is decoded by an
independent GStreamer pipeline ending in appsink. Only samples produced after
jpegdec are counted as decoded frames.
"""

from __future__ import annotations

import argparse
import datetime as dt
import ipaddress
import os
import re
import resource
import socket
import sys
import termios
import threading
import time
from dataclasses import dataclass, field
from typing import Dict, List, Mapping, Optional, Sequence, Tuple
from urllib.parse import urlsplit, urlunsplit


AUTH_KEY_RE = re.compile(r"[0-9A-Fa-f]{64}\Z")
HEADER_NAME_RE = re.compile(r"[!#$%&'*+.^_`|~0-9A-Za-z-]+\Z")
SESSION_TOKEN_RE = re.compile(r"[A-Za-z0-9._~+:-]{1,128}\Z")
STATUS_LINE_RE = re.compile(r"RTSP/1\.0 ([0-9]{3}) ([\x20-\x7e]+)\Z")
PORT_PAIR_RE = re.compile(r"([0-9]{1,5})-([0-9]{1,5})\Z")

MAX_RTSP_HEADER_BYTES = 16 * 1024
MAX_RTSP_BODY_BYTES = 64 * 1024
MAX_URI_BYTES = 512
UDP_PAIR_ATTEMPTS = 100
USER_AGENT = "node-camera-auth-decode-probe/1.0"
REQUIRED_PUBLIC_METHODS = {"OPTIONS", "DESCRIBE", "SETUP", "PLAY", "TEARDOWN"}


class ProbeError(RuntimeError):
    """Expected, sanitized probe failure."""


def _safe_text(value: object, limit: int = 400) -> str:
    """Remove terminal control characters and bound diagnostic text."""

    text = str(value)
    cleaned = "".join(ch if 0x20 <= ord(ch) <= 0x7E else "?" for ch in text)
    if len(cleaned) > limit:
        return cleaned[:limit] + "..."
    return cleaned


def _disable_core_dumps() -> None:
    """Best-effort reduction of accidental secret persistence."""

    try:
        resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    except (OSError, ValueError):
        pass


@dataclass(frozen=True)
class RtspEndpoint:
    host: str
    port: int
    path: str
    uri: str


def parse_rtsp_url(value: str) -> RtspEndpoint:
    """Parse the intentionally narrow IPv4 RTSP URL accepted by the firmware."""

    try:
        parts = urlsplit(value)
    except ValueError as exc:
        raise ProbeError(f"invalid RTSP URL: {_safe_text(exc)}") from None

    if parts.scheme.lower() != "rtsp":
        raise ProbeError("URL scheme must be rtsp")
    if parts.username is not None or parts.password is not None:
        raise ProbeError("credentials are forbidden in the RTSP URL")
    if parts.query or parts.fragment:
        raise ProbeError("RTSP URL query strings and fragments are not supported")
    if parts.hostname is None:
        raise ProbeError("RTSP URL must contain an IPv4 address")

    try:
        address = ipaddress.ip_address(parts.hostname)
    except ValueError:
        raise ProbeError(
            "RTSP host must be an IPv4 literal; DNS is intentionally avoided for bounded operation"
        ) from None
    if address.version != 4:
        raise ProbeError("only IPv4 RTSP endpoints are supported by this probe")

    try:
        port = parts.port if parts.port is not None else 554
    except ValueError as exc:
        raise ProbeError(f"invalid RTSP port: {_safe_text(exc)}") from None
    if not 1 <= port <= 65535:
        raise ProbeError("RTSP port must be in the range 1..65535")

    path = parts.path or "/"
    if not path.startswith("/"):
        raise ProbeError("RTSP path must be absolute")
    try:
        encoded_path = path.encode("ascii")
    except UnicodeEncodeError:
        raise ProbeError("RTSP path must contain ASCII characters only") from None
    if not encoded_path or len(encoded_path) > MAX_URI_BYTES:
        raise ProbeError(f"RTSP path must be at most {MAX_URI_BYTES} ASCII bytes")
    if any(byte < 0x21 or byte > 0x7E for byte in encoded_path):
        raise ProbeError("RTSP path contains whitespace or control characters")

    host = str(address)
    uri = urlunsplit(("rtsp", f"{host}:{port}", path, "", ""))
    if len(uri.encode("ascii")) > MAX_URI_BYTES:
        raise ProbeError(f"RTSP URI must be at most {MAX_URI_BYTES} ASCII bytes")
    return RtspEndpoint(host=host, port=port, path=path, uri=uri)


def prompt_auth_key() -> str:
    """Read the 64-hex Bearer key only from a no-echo controlling terminal."""

    flags = os.O_RDWR | getattr(os, "O_NOCTTY", 0) | getattr(os, "O_CLOEXEC", 0)
    try:
        fd = os.open("/dev/tty", flags)
    except OSError:
        raise ProbeError(
            "a controlling terminal with no-echo input is required for the authentication key"
        ) from None

    original = None
    raw = bytearray()
    try:
        try:
            original = termios.tcgetattr(fd)
            hidden = original.copy()
            hidden[3] &= ~(termios.ECHO | termios.ECHONL)
            termios.tcsetattr(fd, termios.TCSAFLUSH, hidden)
        except (OSError, termios.error):
            raise ProbeError(
                "could not disable terminal echo; authentication aborted"
            ) from None

        os.write(fd, b"RTSP Bearer key (64 hex characters): ")
        while True:
            chunk = os.read(fd, 1)
            if not chunk:
                raise ProbeError(
                    "authentication input ended before a key was read"
                )
            if chunk in (b"\n", b"\r"):
                break
            if len(raw) >= 64:
                raise ProbeError(
                    "authentication key must be exactly 64 hexadecimal characters"
                )
            raw.extend(chunk)
        os.write(fd, b"\n")
        try:
            key = raw.decode("ascii")
        except UnicodeDecodeError:
            raise ProbeError(
                "authentication key must contain hexadecimal characters only"
            ) from None
        if AUTH_KEY_RE.fullmatch(key) is None:
            key = ""
            raise ProbeError(
                "authentication key must be exactly 64 hexadecimal characters"
            )
        return key
    except OSError as exc:
        raise ProbeError(
            f"secure terminal input failed: {_safe_text(exc)}"
        ) from None
    finally:
        for index in range(len(raw)):
            raw[index] = 0
        if original is not None:
            try:
                termios.tcsetattr(fd, termios.TCSAFLUSH, original)
            except (OSError, termios.error):
                pass
        os.close(fd)


@dataclass(frozen=True)
class RtspResponse:
    status: int
    reason: str
    cseq: int
    headers: Mapping[str, Tuple[str, ...]]
    body: bytes

    def one_header(self, name: str, *, required: bool = False) -> Optional[str]:
        values = self.headers.get(name.lower(), ())
        if len(values) > 1:
            raise ProbeError(f"RTSP response contains duplicate {name} headers")
        if not values:
            if required:
                raise ProbeError(f"RTSP response is missing required {name} header")
            return None
        return values[0]


class RtspControl:
    """Bounded RTSP/1.0 request/response transport over TCP."""

    def __init__(self, sock: socket.socket, response_timeout: float):
        self._socket = sock
        self._response_timeout = response_timeout
        self._buffer = bytearray()
        self._next_cseq = 1
        self._closed = False

    @classmethod
    def connect(
        cls, endpoint: RtspEndpoint, connect_timeout: float, response_timeout: float
    ) -> "RtspControl":
        sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
        try:
            sock.settimeout(connect_timeout)
            sock.connect((endpoint.host, endpoint.port))
            sock.setsockopt(socket.SOL_SOCKET, socket.SO_KEEPALIVE, 1)
            sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        except OSError as exc:
            sock.close()
            raise ProbeError(
                f"RTSP TCP connection to {endpoint.host}:{endpoint.port} failed: "
                f"{_safe_text(exc)}"
            ) from None
        return cls(sock, response_timeout)

    def close(self) -> None:
        if self._closed:
            return
        self._closed = True
        try:
            self._socket.shutdown(socket.SHUT_RDWR)
        except OSError:
            pass
        self._socket.close()
        self._buffer.clear()

    def request(
        self,
        method: str,
        uri: str,
        auth_key: str,
        extra_headers: Optional[Mapping[str, str]] = None,
    ) -> RtspResponse:
        if self._closed:
            raise ProbeError("RTSP control connection is closed")
        if method not in REQUIRED_PUBLIC_METHODS:
            raise ProbeError(f"unsupported probe RTSP method: {_safe_text(method)}")
        if AUTH_KEY_RE.fullmatch(auth_key) is None:
            raise ProbeError("refusing to send an invalid authentication key")
        self._validate_request_value(uri, "RTSP URI", allow_space=False)

        cseq = self._next_cseq
        self._next_cseq += 1
        lines = [
            f"{method} {uri} RTSP/1.0",
            f"CSeq: {cseq}",
            f"User-Agent: {USER_AGENT}",
            f"Authorization: Bearer {auth_key}",
        ]
        for name, value in (extra_headers or {}).items():
            if HEADER_NAME_RE.fullmatch(name) is None:
                raise ProbeError("invalid RTSP request header name")
            self._validate_request_value(value, f"{name} header", allow_space=True)
            if name.lower() in {"authorization", "cseq", "content-length"}:
                raise ProbeError(f"caller may not override the {name} header")
            lines.append(f"{name}: {value}")

        request_bytes = ("\r\n".join(lines) + "\r\n\r\n").encode("ascii")
        try:
            self._send_all(request_bytes, self._response_timeout)
        finally:
            request_bytes = b""
            lines.clear()
        return self._receive_response(cseq, self._response_timeout)

    @staticmethod
    def _validate_request_value(value: str, label: str, *, allow_space: bool) -> None:
        try:
            encoded = value.encode("ascii")
        except UnicodeEncodeError:
            raise ProbeError(f"{label} must contain ASCII characters only") from None
        lower_bound = 0x20 if allow_space else 0x21
        if not encoded or any(byte < lower_bound or byte > 0x7E for byte in encoded):
            raise ProbeError(f"{label} contains invalid whitespace or control characters")

    def _send_all(self, payload: bytes, timeout: float) -> None:
        deadline = time.monotonic() + timeout
        sent = 0
        while sent < len(payload):
            remaining = deadline - time.monotonic()
            if remaining <= 0:
                raise ProbeError("RTSP request send timed out")
            self._socket.settimeout(remaining)
            try:
                count = self._socket.send(payload[sent:])
            except socket.timeout:
                raise ProbeError("RTSP request send timed out") from None
            except OSError as exc:
                raise ProbeError(f"RTSP request send failed: {_safe_text(exc)}") from None
            if count <= 0:
                raise ProbeError("RTSP control connection closed while sending a request")
            sent += count

    def _receive_more(self, deadline: float) -> None:
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            raise ProbeError("RTSP response timed out")
        self._socket.settimeout(remaining)
        try:
            chunk = self._socket.recv(4096)
        except socket.timeout:
            raise ProbeError("RTSP response timed out") from None
        except OSError as exc:
            raise ProbeError(f"RTSP response receive failed: {_safe_text(exc)}") from None
        if not chunk:
            raise ProbeError("RTSP control connection closed before a complete response")
        self._buffer.extend(chunk)

    def _receive_response(self, expected_cseq: int, timeout: float) -> RtspResponse:
        deadline = time.monotonic() + timeout
        marker = b"\r\n\r\n"
        while True:
            marker_at = self._buffer.find(marker)
            if marker_at >= 0:
                break
            if len(self._buffer) > MAX_RTSP_HEADER_BYTES:
                raise ProbeError("RTSP response headers exceed the safety limit")
            self._receive_more(deadline)
        if marker_at > MAX_RTSP_HEADER_BYTES:
            raise ProbeError("RTSP response headers exceed the safety limit")

        header_block = bytes(self._buffer[:marker_at])
        del self._buffer[: marker_at + len(marker)]
        status, reason, headers = self._parse_headers(header_block)

        cseq_text = self._single_header(headers, "cseq", required=True)
        if cseq_text is None or not cseq_text.isdigit():
            raise ProbeError("RTSP response CSeq is not a decimal integer")
        cseq = int(cseq_text, 10)
        if cseq != expected_cseq:
            raise ProbeError(
                f"RTSP response CSeq mismatch: expected {expected_cseq}, received {cseq}"
            )

        if "transfer-encoding" in headers:
            raise ProbeError("RTSP Transfer-Encoding responses are not supported")
        length_text = self._single_header(headers, "content-length", required=False)
        if length_text is None:
            body_length = 0
        elif not length_text.isdigit():
            raise ProbeError("RTSP Content-Length is not a decimal integer")
        else:
            body_length = int(length_text, 10)
        if body_length > MAX_RTSP_BODY_BYTES:
            raise ProbeError("RTSP response body exceeds the safety limit")
        while len(self._buffer) < body_length:
            self._receive_more(deadline)
        body = bytes(self._buffer[:body_length])
        del self._buffer[:body_length]
        return RtspResponse(status, reason, cseq, headers, body)

    @staticmethod
    def _parse_headers(
        header_block: bytes,
    ) -> Tuple[int, str, Dict[str, Tuple[str, ...]]]:
        try:
            lines = header_block.decode("ascii").split("\r\n")
        except UnicodeDecodeError:
            raise ProbeError("RTSP response headers are not ASCII") from None
        if not lines:
            raise ProbeError("RTSP response has no status line")
        status_match = STATUS_LINE_RE.fullmatch(lines[0])
        if status_match is None:
            raise ProbeError("malformed RTSP status line")
        status = int(status_match.group(1), 10)
        if not 100 <= status <= 599:
            raise ProbeError("RTSP response status code is out of range")

        collected: Dict[str, List[str]] = {}
        for line in lines[1:]:
            if not line or line[0] in " \t" or ":" not in line:
                raise ProbeError("malformed RTSP response header")
            name, value = line.split(":", 1)
            if HEADER_NAME_RE.fullmatch(name) is None:
                raise ProbeError("invalid RTSP response header name")
            value = value.strip(" \t")
            if any(ord(ch) < 0x20 or ord(ch) > 0x7E for ch in value):
                raise ProbeError("RTSP response header contains control characters")
            collected.setdefault(name.lower(), []).append(value)
        frozen = {name: tuple(values) for name, values in collected.items()}
        return status, status_match.group(2), frozen

    @staticmethod
    def _single_header(
        headers: Mapping[str, Tuple[str, ...]], name: str, *, required: bool
    ) -> Optional[str]:
        values = headers.get(name, ())
        if len(values) > 1:
            raise ProbeError(f"RTSP response contains duplicate {name} headers")
        if not values:
            if required:
                raise ProbeError(f"RTSP response is missing required {name} header")
            return None
        return values[0]


def expect_ok(response: RtspResponse, method: str) -> None:
    if response.status == 401:
        raise ProbeError(f"server rejected Bearer authentication for {method}")
    if response.status != 200:
        raise ProbeError(
            f"{method} failed with RTSP {response.status} {_safe_text(response.reason)}"
        )


def validate_options(response: RtspResponse) -> None:
    expect_ok(response, "OPTIONS")
    public = response.one_header("Public", required=True)
    assert public is not None
    methods = {item.strip().upper() for item in public.split(",") if item.strip()}
    missing = REQUIRED_PUBLIC_METHODS - methods
    if missing:
        raise ProbeError(
            "OPTIONS Public header is missing required methods: "
            + ", ".join(sorted(missing))
        )


def _track_uri_from_sdp(endpoint: RtspEndpoint, body: bytes) -> str:
    try:
        sdp = body.decode("ascii")
    except UnicodeDecodeError:
        raise ProbeError("DESCRIBE SDP is not ASCII") from None
    lines = [line.strip() for line in sdp.replace("\r\n", "\n").split("\n") if line]
    if "v=0" not in lines:
        raise ProbeError("DESCRIBE SDP is missing v=0")

    video_payload_26 = False
    jpeg_mapping = False
    media_controls: List[str] = []
    for line in lines:
        if line.startswith("m=video "):
            fields = line.split()
            if len(fields) >= 4 and fields[2].upper() == "RTP/AVP" and "26" in fields[3:]:
                video_payload_26 = True
        elif line.lower().startswith("a=rtpmap:26 "):
            mapping = line.split(None, 1)
            if len(mapping) == 2 and mapping[1].upper() == "JPEG/90000":
                jpeg_mapping = True
        elif line.startswith("a=control:"):
            control = line[len("a=control:") :].strip()
            if control and control != "*":
                media_controls.append(control)
    if not video_payload_26 or not jpeg_mapping:
        raise ProbeError("DESCRIBE SDP does not advertise RTP/AVP JPEG payload 26 at 90000 Hz")
    if media_controls != ["trackID=0"]:
        raise ProbeError("DESCRIBE SDP must advertise exactly a=control:trackID=0")

    track_uri = endpoint.uri.rstrip("/") + "/trackID=0"
    if len(track_uri.encode("ascii")) > MAX_URI_BYTES:
        raise ProbeError("derived RTSP track URI exceeds the safety limit")
    return track_uri


def validate_describe(response: RtspResponse, endpoint: RtspEndpoint) -> str:
    expect_ok(response, "DESCRIBE")
    content_type = response.one_header("Content-Type", required=True)
    assert content_type is not None
    if content_type.split(";", 1)[0].strip().lower() != "application/sdp":
        raise ProbeError("DESCRIBE response Content-Type is not application/sdp")
    if not response.body:
        raise ProbeError("DESCRIBE returned an empty SDP body")
    return _track_uri_from_sdp(endpoint, response.body)


def _parse_port_pair(value: str, label: str) -> Tuple[int, int]:
    match = PORT_PAIR_RE.fullmatch(value)
    if match is None:
        raise ProbeError(f"invalid {label} port pair in RTSP Transport response")
    first, second = (int(match.group(1), 10), int(match.group(2), 10))
    if not (1 <= first <= 65534 and second == first + 1):
        raise ProbeError(f"invalid {label} port pair in RTSP Transport response")
    return first, second


def _parse_session_header(value: str) -> Tuple[str, Optional[int]]:
    fields = [item.strip() for item in value.split(";")]
    token = fields[0]
    if SESSION_TOKEN_RE.fullmatch(token) is None:
        raise ProbeError("RTSP Session header contains an invalid session token")
    timeout: Optional[int] = None
    for parameter_field in fields[1:]:
        if not parameter_field:
            continue
        if "=" not in parameter_field:
            raise ProbeError("RTSP Session header contains an invalid parameter")
        name, parameter = (part.strip() for part in parameter_field.split("=", 1))
        if name.lower() != "timeout" or timeout is not None or not parameter.isdigit():
            raise ProbeError("RTSP Session header contains an unsupported parameter")
        timeout = int(parameter, 10)
        if not 1 <= timeout <= 86400:
            raise ProbeError("RTSP session timeout is out of range")
    return token, timeout


def validate_setup(
    response: RtspResponse, client_rtp_port: int, client_rtcp_port: int
) -> str:
    expect_ok(response, "SETUP")
    session_header = response.one_header("Session", required=True)
    transport_header = response.one_header("Transport", required=True)
    assert session_header is not None and transport_header is not None
    session_id, _ = _parse_session_header(session_header)

    fields = [item.strip() for item in transport_header.split(";") if item.strip()]
    if not fields or fields[0].upper() != "RTP/AVP":
        raise ProbeError("SETUP did not select UDP RTP/AVP transport")
    flags = set()
    parameters: Dict[str, str] = {}
    for transport_field in fields[1:]:
        if "=" not in transport_field:
            flags.add(transport_field.lower())
            continue
        name, value = (part.strip() for part in transport_field.split("=", 1))
        name = name.lower()
        if name in parameters:
            raise ProbeError(f"duplicate {name} parameter in RTSP Transport response")
        parameters[name] = value
    if "unicast" not in flags or "multicast" in flags or "interleaved" in parameters:
        raise ProbeError("SETUP response is not unicast UDP RTP")
    returned_client_pair = _parse_port_pair(
        parameters.get("client_port", ""), "client"
    )
    if returned_client_pair != (client_rtp_port, client_rtcp_port):
        raise ProbeError("SETUP response changed the requested client UDP ports")
    _parse_port_pair(parameters.get("server_port", ""), "server")
    ssrc = parameters.get("ssrc")
    if ssrc is not None and re.fullmatch(r"[0-9A-Fa-f]{8}", ssrc) is None:
        raise ProbeError("SETUP response contains an invalid RTP SSRC")
    return session_id


def validate_play(response: RtspResponse, session_id: str) -> None:
    expect_ok(response, "PLAY")
    session_header = response.one_header("Session", required=True)
    rtp_info = response.one_header("RTP-Info", required=True)
    assert session_header is not None and rtp_info is not None
    returned_session, _ = _parse_session_header(session_header)
    if returned_session != session_id:
        raise ProbeError("PLAY response Session does not match SETUP")
    if (
        re.search(r"(?:^|;)seq=[0-9]+(?:;|$)", rtp_info) is None
        or re.search(r"(?:^|;)rtptime=[0-9]+(?:;|$)", rtp_info) is None
        or "url=" not in rtp_info
    ):
        raise ProbeError("PLAY response contains malformed RTP-Info")


def validate_teardown(response: RtspResponse) -> None:
    expect_ok(response, "TEARDOWN")


def reserve_udp_pair(start_port: int) -> Tuple[socket.socket, socket.socket, int, int]:
    """Reserve a bounded scan of consecutive even/odd IPv4 UDP ports."""

    for offset in range(0, UDP_PAIR_ATTEMPTS * 2, 2):
        rtp_port = start_port + offset
        rtcp_port = rtp_port + 1
        if rtcp_port > 65535:
            break
        rtp_socket = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        rtcp_socket = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
        try:
            for candidate in (rtp_socket, rtcp_socket):
                try:
                    candidate.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 1024 * 1024)
                except OSError:
                    pass
            rtp_socket.bind(("0.0.0.0", rtp_port))
            rtcp_socket.bind(("0.0.0.0", rtcp_port))
            return rtp_socket, rtcp_socket, rtp_port, rtcp_port
        except OSError:
            rtp_socket.close()
            rtcp_socket.close()
    final_port = min(65535, start_port + UDP_PAIR_ATTEMPTS * 2 - 1)
    raise ProbeError(
        f"could not reserve a consecutive UDP port pair in {start_port}..{final_port}"
    )


def load_gstreamer():
    """Load PyGObject/GStreamer and prove every required decoder element exists."""

    try:
        import gi

        gi.require_version("Gst", "1.0")
        gi.require_version("Gio", "2.0")
        from gi.repository import Gio, Gst
    except (ImportError, ValueError) as exc:
        raise ProbeError(
            "Python GObject/GStreamer bindings are unavailable: " + _safe_text(exc)
        ) from None

    Gst.init(None)
    required = (
        "udpsrc",
        "rtpjitterbuffer",
        "rtpjpegdepay",
        "jpegdec",
        "videoconvert",
        "capsfilter",
        "appsink",
    )
    missing = [name for name in required if Gst.ElementFactory.find(name) is None]
    if missing:
        raise ProbeError("missing required GStreamer elements: " + ", ".join(missing))
    return Gst, Gio


@dataclass
class DecoderMetrics:
    frames: int = 0
    first_frame_monotonic: Optional[float] = None
    last_frame_monotonic: Optional[float] = None
    last_frame_wall: Optional[float] = None
    width: Optional[int] = None
    height: Optional[int] = None
    pixel_format: Optional[str] = None
    error_count: int = 0
    warning_count: int = 0
    errors: List[str] = field(default_factory=list)
    warnings: List[str] = field(default_factory=list)
    _lock: threading.Lock = field(default_factory=threading.Lock, repr=False)

    def record_sample(self, sample) -> None:
        caps = sample.get_caps()
        buffer = sample.get_buffer()
        if caps is None or caps.get_size() != 1 or buffer is None:
            raise ProbeError("appsink received a decoded sample without caps or buffer")
        structure = caps.get_structure(0)
        width_ok, width = structure.get_int("width")
        height_ok, height = structure.get_int("height")
        pixel_format = structure.get_string("format")
        if (
            not width_ok
            or not height_ok
            or width <= 0
            or height <= 0
            or pixel_format != "RGB"
        ):
            raise ProbeError("appsink received invalid decoded video caps")
        minimum_bytes = width * height * 3
        if buffer.get_size() < minimum_bytes:
            raise ProbeError("appsink received an undersized decoded RGB frame")

        monotonic_now = time.monotonic()
        wall_now = time.time()
        with self._lock:
            if self.frames == 0:
                self.first_frame_monotonic = monotonic_now
            self.frames += 1
            self.last_frame_monotonic = monotonic_now
            self.last_frame_wall = wall_now
            self.width = width
            self.height = height
            self.pixel_format = pixel_format

    def record_error(self, message: str) -> None:
        message = _safe_text(message)
        with self._lock:
            self.error_count += 1
            if len(self.errors) < 20:
                self.errors.append(message)

    def record_warning(self, message: str) -> None:
        message = _safe_text(message)
        with self._lock:
            self.warning_count += 1
            if len(self.warnings) < 20:
                self.warnings.append(message)

    def snapshot(self) -> Dict[str, object]:
        with self._lock:
            return {
                "frames": self.frames,
                "first_frame_monotonic": self.first_frame_monotonic,
                "last_frame_monotonic": self.last_frame_monotonic,
                "last_frame_wall": self.last_frame_wall,
                "width": self.width,
                "height": self.height,
                "pixel_format": self.pixel_format,
                "error_count": self.error_count,
                "warning_count": self.warning_count,
                "errors": tuple(self.errors),
                "warnings": tuple(self.warnings),
            }


class GstreamerDecoder:
    """UDP RTP/JPEG -> decoded raw RGB appsink pipeline."""

    def __init__(
        self,
        Gst,
        Gio,
        rtp_socket: socket.socket,
        jitter_latency_ms: int,
        metrics: DecoderMetrics,
    ):
        self._Gst = Gst
        self._Gio = Gio
        self._metrics = metrics
        self._pipeline = Gst.Pipeline.new("rtp-jpeg-decode-probe")
        if self._pipeline is None:
            raise ProbeError("could not create GStreamer pipeline")

        names = (
            "udpsrc",
            "rtpjitterbuffer",
            "rtpjpegdepay",
            "jpegdec",
            "videoconvert",
            "capsfilter",
            "appsink",
        )
        elements = []
        for index, factory_name in enumerate(names):
            element = Gst.ElementFactory.make(factory_name, f"probe-{index}-{factory_name}")
            if element is None:
                raise ProbeError(f"could not create GStreamer element {factory_name}")
            self._pipeline.add(element)
            elements.append(element)
        (
            self._source,
            self._jitter,
            self._depay,
            self._jpegdec,
            self._convert,
            self._capsfilter,
            self._appsink,
        ) = elements

        duplicated_fd = os.dup(rtp_socket.fileno())
        try:
            self._gio_socket = Gio.Socket.new_from_fd(duplicated_fd)
        except Exception as exc:
            os.close(duplicated_fd)
            raise ProbeError(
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
        self._capsfilter.set_property("caps", Gst.Caps.from_string("video/x-raw,format=RGB"))
        self._appsink.set_property("emit-signals", True)
        self._appsink.set_property("sync", False)
        self._appsink.set_property("max-buffers", 4)
        self._appsink.set_property("drop", True)
        self._appsink.set_property("enable-last-sample", False)
        self._appsink.set_property("wait-on-eos", False)
        self._appsink.connect("new-sample", self._on_new_sample)

        for upstream, downstream in zip(elements, elements[1:]):
            if not upstream.link(downstream):
                raise ProbeError(
                    f"could not link GStreamer {upstream.get_name()} to {downstream.get_name()}"
                )
        self._bus = self._pipeline.get_bus()
        self._started = False

    def _on_new_sample(self, sink):
        sample = sink.emit("pull-sample")
        if sample is None:
            self._metrics.record_error("appsink signaled a sample but returned none")
            return self._Gst.FlowReturn.ERROR
        try:
            self._metrics.record_sample(sample)
        except Exception as exc:
            self._metrics.record_error(_safe_text(exc))
            return self._Gst.FlowReturn.ERROR
        return self._Gst.FlowReturn.OK

    def start(self) -> None:
        result = self._pipeline.set_state(self._Gst.State.PLAYING)
        if result == self._Gst.StateChangeReturn.FAILURE:
            raise ProbeError("GStreamer pipeline rejected PLAYING state")
        # A UDP live pipeline may remain asynchronously pending until its first
        # RTP packet. Do not wait for data before SETUP/PLAY tells the server to
        # send it; asynchronous failures are collected from the bus below.
        result, current, pending = self._pipeline.get_state(0)
        if result == self._Gst.StateChangeReturn.FAILURE:
            raise ProbeError("GStreamer pipeline failed while entering PLAYING state")
        if current != self._Gst.State.PLAYING and pending != self._Gst.State.PLAYING:
            raise ProbeError("GStreamer pipeline did not begin entering PLAYING state")
        self.poll_bus()
        if int(self._metrics.snapshot()["error_count"]) > 0:
            raise ProbeError("GStreamer pipeline reported an asynchronous startup error")
        self._started = True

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
                self._metrics.record_error(detail)
            elif message.type == self._Gst.MessageType.WARNING:
                warning, debug = message.parse_warning()
                detail = f"GStreamer warning from {source}: {warning.message}"
                if debug:
                    detail += f" ({_safe_text(debug, 200)})"
                self._metrics.record_warning(detail)
            else:
                self._metrics.record_error("GStreamer pipeline reached EOS unexpectedly")

    def stop(self) -> None:
        if self._pipeline is None:
            return
        self.poll_bus()
        self._pipeline.set_state(self._Gst.State.NULL)
        self._pipeline.get_state(2 * self._Gst.SECOND)
        self._started = False


@dataclass
class ProtocolProgress:
    options: bool = False
    describe: bool = False
    setup: bool = False
    play: bool = False
    keepalive_count: int = 0
    teardown_attempted: bool = False
    teardown: bool = False

    def complete(self) -> bool:
        return (
            self.options
            and self.describe
            and self.setup
            and self.play
            and self.keepalive_count > 0
            and self.teardown
        )


def _log_response(label: str, response: RtspResponse) -> None:
    print(f"{label}: RTSP {response.status}, CSeq {response.cseq}", flush=True)


def _append_error(errors: List[str], message: str) -> None:
    cleaned = _safe_text(message)
    if cleaned not in errors:
        errors.append(cleaned)


def _format_utc(timestamp: Optional[float]) -> str:
    if timestamp is None:
        return "none"
    value = dt.datetime.fromtimestamp(timestamp, tz=dt.timezone.utc)
    return value.isoformat(timespec="milliseconds").replace("+00:00", "Z")


def _print_summary(
    success: bool,
    metrics: Mapping[str, object],
    progress: ProtocolProgress,
    playback_elapsed: float,
    errors: Sequence[str],
) -> None:
    frames = int(metrics["frames"])
    first = metrics["first_frame_monotonic"]
    last = metrics["last_frame_monotonic"]
    stream_fps = frames / playback_elapsed if playback_elapsed > 0 else 0.0
    if frames > 1 and isinstance(first, float) and isinstance(last, float) and last > first:
        interframe_fps = (frames - 1) / (last - first)
    else:
        interframe_fps = 0.0
    if isinstance(last, float):
        last_age = max(0.0, time.monotonic() - last)
        last_age_text = f"{last_age:.3f}"
    else:
        last_age_text = "none"
    width = metrics["width"]
    height = metrics["height"]
    pixel_format = metrics["pixel_format"]
    caps_text = (
        f"{width}x{height} {pixel_format}"
        if width is not None and height is not None and pixel_format is not None
        else "none"
    )

    print("\nAuthenticated RTSP decode probe summary")
    print(f"result={ 'PASS' if success else 'FAIL' }")
    print(f"decoded_frames={frames}")
    print(f"decoded_fps_playback_window={stream_fps:.3f}")
    print(f"decoded_fps_interframe={interframe_fps:.3f}")
    print(f"decoded_caps={caps_text}")
    print(f"last_frame_utc={_format_utc(metrics['last_frame_wall'])}")
    print(f"last_frame_age_seconds={last_age_text}")
    print(f"keepalive_successes={progress.keepalive_count}")
    print(f"teardown_attempted={str(progress.teardown_attempted).lower()}")
    print(f"teardown_success={str(progress.teardown).lower()}")
    print(f"gstreamer_error_count={metrics['error_count']}")
    print(f"gstreamer_warning_count={metrics['warning_count']}")
    print(f"reported_error_count={len(errors)}")
    for message in errors:
        print(f"error={message}")
    for warning in metrics["warnings"]:
        print(f"warning={warning}")


def run_probe(args: argparse.Namespace, endpoint: RtspEndpoint) -> int:
    metrics = DecoderMetrics()
    progress = ProtocolProgress()
    errors: List[str] = []
    control: Optional[RtspControl] = None
    rtp_socket: Optional[socket.socket] = None
    rtcp_socket: Optional[socket.socket] = None
    decoder: Optional[GstreamerDecoder] = None
    auth_key = ""
    session_id: Optional[str] = None
    play_started: Optional[float] = None
    play_finished: Optional[float] = None
    interrupted = False

    try:
        Gst, Gio = load_gstreamer()
        auth_key = prompt_auth_key()
        print(
            f"Connecting to authenticated RTSP endpoint {endpoint.host}:{endpoint.port}{endpoint.path}",
            flush=True,
        )
        control = RtspControl.connect(
            endpoint, args.connect_timeout, args.response_timeout
        )

        response = control.request("OPTIONS", endpoint.uri, auth_key)
        validate_options(response)
        progress.options = True
        _log_response("OPTIONS", response)

        response = control.request(
            "DESCRIBE",
            endpoint.uri,
            auth_key,
            {"Accept": "application/sdp"},
        )
        track_uri = validate_describe(response, endpoint)
        progress.describe = True
        _log_response("DESCRIBE", response)

        rtp_socket, rtcp_socket, rtp_port, rtcp_port = reserve_udp_pair(
            args.client_port_start
        )
        decoder = GstreamerDecoder(
            Gst, Gio, rtp_socket, args.jitter_latency_ms, metrics
        )
        decoder.start()
        print(
            "GStreamer pipeline PLAYING: UDP RTP/JPEG -> rtpjitterbuffer -> "
            "rtpjpegdepay -> jpegdec -> videoconvert -> RGB appsink"
        )
        print(f"Reserved client UDP ports RTP={rtp_port}, RTCP={rtcp_port}")

        response = control.request(
            "SETUP",
            track_uri,
            auth_key,
            {"Transport": f"RTP/AVP;unicast;client_port={rtp_port}-{rtcp_port}"},
        )
        session_id = validate_setup(response, rtp_port, rtcp_port)
        progress.setup = True
        _log_response("SETUP", response)

        response = control.request(
            "PLAY", endpoint.uri, auth_key, {"Session": session_id}
        )
        validate_play(response, session_id)
        progress.play = True
        play_started = time.monotonic()
        _log_response("PLAY", response)

        end_at = play_started + args.duration
        first_frame_deadline = play_started + args.first_frame_timeout
        next_keepalive = play_started + args.keepalive_interval
        while time.monotonic() < end_at:
            assert decoder is not None and control is not None and session_id is not None
            decoder.poll_bus()
            snapshot = metrics.snapshot()
            if int(snapshot["error_count"]) > 0:
                raise ProbeError(str(snapshot["errors"][0]))

            now = time.monotonic()
            if int(snapshot["frames"]) == 0 and now >= first_frame_deadline:
                raise ProbeError(
                    f"no decoded frame reached appsink within {args.first_frame_timeout:.1f} seconds"
                )
            if now >= next_keepalive:
                response = control.request(
                    "OPTIONS",
                    endpoint.uri,
                    auth_key,
                    {"Session": session_id},
                )
                validate_options(response)
                progress.keepalive_count += 1
                _log_response("OPTIONS keepalive", response)
                next_keepalive = time.monotonic() + args.keepalive_interval
            time.sleep(0.05)
    except KeyboardInterrupt:
        interrupted = True
        _append_error(errors, "probe interrupted")
    except ProbeError as exc:
        _append_error(errors, str(exc))
    except (OSError, ValueError) as exc:
        _append_error(errors, f"host runtime failure: {_safe_text(exc)}")
    except Exception as exc:
        _append_error(
            errors,
            f"unexpected {type(exc).__name__}: {_safe_text(exc)}",
        )
    finally:
        if control is not None and session_id is not None:
            progress.teardown_attempted = True
            try:
                response = control.request(
                    "TEARDOWN",
                    endpoint.uri,
                    auth_key,
                    {"Session": session_id},
                )
                validate_teardown(response)
                progress.teardown = True
                _log_response("TEARDOWN", response)
            except Exception as exc:
                _append_error(errors, f"TEARDOWN failed: {_safe_text(exc)}")
        if decoder is not None:
            try:
                decoder.stop()
            except Exception as exc:
                _append_error(errors, f"GStreamer shutdown failed: {_safe_text(exc)}")
        if play_started is not None:
            # This bounds the same interval in which appsink was able to count
            # frames, including any packet decoded while TEARDOWN completed.
            play_finished = time.monotonic()
        if control is not None:
            control.close()
        if rtp_socket is not None:
            rtp_socket.close()
        if rtcp_socket is not None:
            rtcp_socket.close()
        auth_key = ""

    snapshot = metrics.snapshot()
    for decoder_error in snapshot["errors"]:
        _append_error(errors, str(decoder_error))
    if int(snapshot["frames"]) < 1:
        _append_error(errors, "zero real frames were decoded by the GStreamer appsink")
    if progress.play and progress.keepalive_count < 1:
        _append_error(errors, "no authenticated RTSP keepalive completed")
    if not progress.complete():
        _append_error(errors, "the required RTSP control sequence did not complete")

    if play_started is not None and play_finished is not None:
        playback_elapsed = max(0.0, play_finished - play_started)
    else:
        playback_elapsed = 0.0
    success = int(snapshot["frames"]) > 0 and progress.complete() and not errors
    _print_summary(success, snapshot, progress, playback_elapsed, errors)
    if interrupted:
        return 130
    return 0 if success else 1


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


def build_argument_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        description=(
            "Perform authenticated RTSP negotiation and independently decode the "
            "firmware's UDP RTP/JPEG stream with GStreamer appsink."
        ),
        formatter_class=argparse.ArgumentDefaultsHelpFormatter,
    )
    parser.add_argument(
        "--url",
        required=True,
        help="RTSP URL with an IPv4 literal and no embedded credentials",
    )
    parser.add_argument(
        "--duration",
        type=_bounded_float("duration", 3.0, 600.0),
        default=15.0,
        help="seconds to observe decoded video after PLAY",
    )
    parser.add_argument(
        "--first-frame-timeout",
        type=_bounded_float("first-frame-timeout", 1.0, 60.0),
        default=10.0,
        help="maximum seconds after PLAY for the first decoded appsink frame",
    )
    parser.add_argument(
        "--connect-timeout",
        type=_bounded_float("connect-timeout", 0.25, 30.0),
        default=5.0,
        help="RTSP TCP connect timeout in seconds",
    )
    parser.add_argument(
        "--response-timeout",
        type=_bounded_float("response-timeout", 0.25, 30.0),
        default=5.0,
        help="wall-clock limit for each RTSP send/response transaction",
    )
    parser.add_argument(
        "--keepalive-interval",
        type=_bounded_float("keepalive-interval", 1.0, 25.0),
        default=5.0,
        help="seconds between authenticated session OPTIONS keepalives",
    )
    parser.add_argument(
        "--client-port-start",
        type=_bounded_int("client-port-start", 1024, 65334),
        default=50000,
        help=f"first even UDP RTP port; at most {UDP_PAIR_ATTEMPTS} pairs are tried",
    )
    parser.add_argument(
        "--jitter-latency-ms",
        type=_bounded_int("jitter-latency-ms", 0, 2000),
        default=100,
        help="GStreamer RTP jitter-buffer latency",
    )
    return parser


def main(argv: Optional[Sequence[str]] = None) -> int:
    _disable_core_dumps()
    parser = build_argument_parser()
    args = parser.parse_args(argv)
    if args.client_port_start % 2 != 0:
        parser.error("--client-port-start must be even")
    if args.first_frame_timeout > args.duration:
        parser.error("--first-frame-timeout may not exceed --duration")
    if args.keepalive_interval >= args.duration:
        parser.error("--keepalive-interval must be shorter than --duration")
    try:
        endpoint = parse_rtsp_url(args.url)
    except ProbeError as exc:
        parser.error(str(exc))
    return run_probe(args, endpoint)


if __name__ == "__main__":
    sys.exit(main())
