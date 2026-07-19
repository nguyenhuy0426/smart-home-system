#!/usr/bin/env python3
"""Bounded authenticated live/stored HTTP JPEG verifier for node-camera."""

from __future__ import annotations

import argparse
import hashlib
import io
import ipaddress
import os
import re
import resource
import socket
import sys
import termios
import time
import warnings
from dataclasses import dataclass
from typing import Dict, Mapping, Optional, Sequence, Tuple
from urllib.parse import urlsplit, urlunsplit


AUTH_KEY_RE = re.compile(r"[0-9A-Fa-f]{64}\Z")
HEADER_NAME_RE = re.compile(r"[!#$%&'*+.^_`|~0-9A-Za-z-]+\Z")
STATUS_LINE_RE = re.compile(r"HTTP/1\.[01] ([0-9]{3})(?: ([\x20-\x7e]*))?\Z")
SNAPSHOT_PATH = "/api/snapshot"
STORAGE_PATH = "/api/storage/latest"
MAX_HTTP_HEADER_BYTES = 16 * 1024
MAX_ALLOWED_BODY_BYTES = 16 * 1024 * 1024
DEFAULT_MAX_BODY_BYTES = 1024 * 1024
MAX_DECODED_PIXELS = 16 * 1024 * 1024
USER_AGENT = "node-camera-snapshot-probe/1.0"


class ProbeError(RuntimeError):
    """Expected failure with a stable process exit code."""

    exit_code = 1


class InputError(ProbeError):
    exit_code = 3


class HttpError(ProbeError):
    exit_code = 4


class DecodeError(ProbeError):
    exit_code = 5


class SaveError(ProbeError):
    exit_code = 6


def _safe_text(value: object, limit: int = 300) -> str:
    text = str(value)
    cleaned = "".join(ch if 0x20 <= ord(ch) <= 0x7E else "?" for ch in text)
    return cleaned if len(cleaned) <= limit else cleaned[:limit] + "..."


def _disable_core_dumps() -> None:
    try:
        resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    except (OSError, ValueError):
        pass


@dataclass(frozen=True)
class SnapshotEndpoint:
    host: str
    port: int
    path: str
    url: str


@dataclass(frozen=True)
class HttpSnapshot:
    status: int
    content_type: str
    body: bytes


@dataclass(frozen=True)
class DecodedJpeg:
    width: int
    height: int
    mode: str


def parse_snapshot_url(value: str) -> SnapshotEndpoint:
    try:
        parts = urlsplit(value)
    except ValueError as exc:
        raise InputError(f"invalid snapshot URL: {_safe_text(exc)}") from None
    if parts.scheme.lower() != "http":
        raise InputError("snapshot URL scheme must be http")
    if parts.username is not None or parts.password is not None:
        raise InputError("credentials are forbidden in the snapshot URL")
    if parts.query or parts.fragment:
        raise InputError("snapshot URL query strings and fragments are not supported")
    if parts.hostname is None:
        raise InputError("snapshot URL must contain an IPv4 address")
    try:
        address = ipaddress.ip_address(parts.hostname)
    except ValueError:
        raise InputError("snapshot host must be an IPv4 literal") from None
    if address.version != 4:
        raise InputError("only IPv4 snapshot endpoints are supported")
    try:
        port = parts.port if parts.port is not None else 80
    except ValueError as exc:
        raise InputError(f"invalid HTTP port: {_safe_text(exc)}") from None
    if not 1 <= port <= 65535:
        raise InputError("HTTP port must be in the range 1..65535")
    if parts.path not in (SNAPSHOT_PATH, STORAGE_PATH):
        raise InputError(
            f"JPEG URL path must be exactly {SNAPSHOT_PATH} or {STORAGE_PATH}"
        )
    host = str(address)
    return SnapshotEndpoint(
        host=host,
        port=port,
        path=parts.path,
        url=urlunsplit(("http", f"{host}:{port}", parts.path, "", "")),
    )


def prompt_auth_key() -> str:
    """Read the key from /dev/tty after disabling echo; never fall back to stdin."""

    flags = os.O_RDWR | getattr(os, "O_NOCTTY", 0) | getattr(os, "O_CLOEXEC", 0)
    try:
        fd = os.open("/dev/tty", flags)
    except OSError:
        raise InputError(
            "a controlling terminal is required for no-echo authentication input"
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
            raise InputError("could not disable terminal echo; authentication aborted") from None

        os.write(fd, b"Camera authentication key (64 hex characters): ")
        while True:
            chunk = os.read(fd, 1)
            if not chunk:
                raise InputError("authentication input ended before a key was read")
            if chunk in (b"\n", b"\r"):
                break
            if len(raw) >= 64:
                raise InputError("authentication key must be exactly 64 hexadecimal characters")
            raw.extend(chunk)
        os.write(fd, b"\n")
        try:
            key = raw.decode("ascii")
        except UnicodeDecodeError:
            raise InputError("authentication key must contain hexadecimal characters only") from None
        if AUTH_KEY_RE.fullmatch(key) is None:
            key = ""
            raise InputError("authentication key must be exactly 64 hexadecimal characters")
        return key
    except OSError as exc:
        raise InputError(f"secure terminal input failed: {_safe_text(exc)}") from None
    finally:
        for index in range(len(raw)):
            raw[index] = 0
        if original is not None:
            try:
                termios.tcsetattr(fd, termios.TCSAFLUSH, original)
            except (OSError, termios.error):
                pass
        os.close(fd)


def _remaining(deadline: float, operation: str) -> float:
    remaining = deadline - time.monotonic()
    if remaining <= 0:
        raise HttpError(f"HTTP {operation} timed out")
    return remaining


def _recv(sock: socket.socket, deadline: float, operation: str, size: int) -> bytes:
    sock.settimeout(_remaining(deadline, operation))
    try:
        return sock.recv(size)
    except socket.timeout:
        raise HttpError(f"HTTP {operation} timed out") from None
    except OSError as exc:
        raise HttpError(f"HTTP {operation} failed: {_safe_text(exc)}") from None


def _send_request(
    sock: socket.socket, endpoint: SnapshotEndpoint, auth_key: str, deadline: float
) -> None:
    if AUTH_KEY_RE.fullmatch(auth_key) is None:
        raise InputError("refusing to send an invalid authentication key")
    request = bytearray()
    request.extend(f"GET {endpoint.path} HTTP/1.1\r\n".encode("ascii"))
    request.extend(f"Host: {endpoint.host}:{endpoint.port}\r\n".encode("ascii"))
    request.extend(f"User-Agent: {USER_AGENT}\r\n".encode("ascii"))
    request.extend(b"Accept: image/jpeg\r\nX-SmartHome-Auth: ")
    request.extend(auth_key.encode("ascii"))
    request.extend(b"\r\nConnection: close\r\n\r\n")
    sent = 0
    try:
        while sent < len(request):
            sock.settimeout(_remaining(deadline, "request send"))
            try:
                count = sock.send(memoryview(request)[sent:])
            except socket.timeout:
                raise HttpError("HTTP request send timed out") from None
            except OSError as exc:
                raise HttpError(f"HTTP request send failed: {_safe_text(exc)}") from None
            if count <= 0:
                raise HttpError("HTTP connection closed while sending the request")
            sent += count
    finally:
        for index in range(len(request)):
            request[index] = 0


def _one_header(
    headers: Mapping[str, Tuple[str, ...]], name: str, *, required: bool = False
) -> Optional[str]:
    values = headers.get(name.lower(), ())
    if len(values) > 1:
        raise HttpError(f"HTTP response contains duplicate {name} headers")
    if not values:
        if required:
            raise HttpError(f"HTTP response is missing required {name} header")
        return None
    return values[0]


def _parse_headers(block: bytes) -> Tuple[int, str, Dict[str, Tuple[str, ...]]]:
    try:
        lines = block.decode("ascii").split("\r\n")
    except UnicodeDecodeError:
        raise HttpError("HTTP response headers are not ASCII") from None
    if not lines:
        raise HttpError("HTTP response has no status line")
    match = STATUS_LINE_RE.fullmatch(lines[0])
    if match is None:
        raise HttpError("malformed HTTP status line")
    status = int(match.group(1), 10)
    if not 100 <= status <= 599:
        raise HttpError("HTTP response status is out of range")
    collected: Dict[str, list[str]] = {}
    for line in lines[1:]:
        if not line or line[0] in " \t" or ":" not in line:
            raise HttpError("malformed HTTP response header")
        name, value = line.split(":", 1)
        if HEADER_NAME_RE.fullmatch(name) is None:
            raise HttpError("invalid HTTP response header name")
        value = value.strip(" \t")
        if any(ord(ch) < 0x20 or ord(ch) > 0x7E for ch in value):
            raise HttpError("HTTP response header contains control characters")
        collected.setdefault(name.lower(), []).append(value)
    return status, match.group(2) or "", {
        name: tuple(values) for name, values in collected.items()
    }


def fetch_snapshot(
    endpoint: SnapshotEndpoint,
    auth_key: str,
    connect_timeout: float,
    request_timeout: float,
    max_body_bytes: int,
) -> HttpSnapshot:
    sock = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    try:
        sock.settimeout(connect_timeout)
        try:
            sock.connect((endpoint.host, endpoint.port))
        except socket.timeout:
            raise HttpError("HTTP connection timed out") from None
        except OSError as exc:
            raise HttpError(
                f"HTTP connection to {endpoint.host}:{endpoint.port} failed: "
                f"{_safe_text(exc)}"
            ) from None

        deadline = time.monotonic() + request_timeout
        _send_request(sock, endpoint, auth_key, deadline)
        received = bytearray()
        marker = b"\r\n\r\n"
        while marker not in received:
            if len(received) > MAX_HTTP_HEADER_BYTES:
                raise HttpError("HTTP response headers exceed the safety limit")
            chunk = _recv(sock, deadline, "response header receive", 4096)
            if not chunk:
                raise HttpError("HTTP connection closed before complete response headers")
            received.extend(chunk)
        marker_at = received.find(marker)
        if marker_at > MAX_HTTP_HEADER_BYTES:
            raise HttpError("HTTP response headers exceed the safety limit")
        status, reason, headers = _parse_headers(bytes(received[:marker_at]))
        body = bytearray(received[marker_at + len(marker) :])
        received.clear()

        if status == 401 or status == 403:
            raise HttpError("server rejected snapshot authentication")
        if status != 200:
            raise HttpError(f"snapshot GET failed with HTTP {status} {_safe_text(reason)}")
        content_type = _one_header(headers, "Content-Type", required=True)
        assert content_type is not None
        if content_type.split(";", 1)[0].strip().lower() != "image/jpeg":
            raise HttpError("snapshot Content-Type is not image/jpeg")
        if endpoint.path == STORAGE_PATH:
            readback = _one_header(headers, "X-SmartHome-Storage-Readback",
                                   required=True)
            if readback != "verified":
                raise HttpError("stored JPEG lacks verified SD-readback evidence")
        if "transfer-encoding" in headers:
            raise HttpError("HTTP Transfer-Encoding responses are not supported")

        length_text = _one_header(headers, "Content-Length")
        expected_length: Optional[int] = None
        if length_text is not None:
            if not length_text.isdigit():
                raise HttpError("HTTP Content-Length is not a decimal integer")
            expected_length = int(length_text, 10)
            if expected_length > max_body_bytes:
                raise HttpError("snapshot body exceeds the configured safety limit")
            if len(body) > expected_length:
                raise HttpError("HTTP response contains bytes beyond Content-Length")

        while expected_length is None or len(body) < expected_length:
            if len(body) > max_body_bytes:
                raise HttpError("snapshot body exceeds the configured safety limit")
            receive_size = min(65536, max_body_bytes - len(body) + 1)
            chunk = _recv(sock, deadline, "snapshot body receive", receive_size)
            if not chunk:
                if expected_length is not None and len(body) != expected_length:
                    raise HttpError("HTTP connection closed before the complete snapshot body")
                break
            body.extend(chunk)
        if len(body) > max_body_bytes:
            raise HttpError("snapshot body exceeds the configured safety limit")
        if expected_length is not None and len(body) != expected_length:
            raise HttpError("snapshot body length does not match Content-Length")
        if not body:
            raise HttpError("snapshot response body is empty")
        return HttpSnapshot(status=status, content_type=content_type, body=bytes(body))
    finally:
        sock.close()


def decode_jpeg(payload: bytes) -> DecodedJpeg:
    try:
        from PIL import Image, ImageFile, UnidentifiedImageError
    except ImportError:
        raise DecodeError("Pillow is required to decode the snapshot JPEG") from None

    previous_truncated_setting = ImageFile.LOAD_TRUNCATED_IMAGES
    ImageFile.LOAD_TRUNCATED_IMAGES = False
    try:
        with warnings.catch_warnings():
            warnings.simplefilter("error", Image.DecompressionBombWarning)
            with Image.open(io.BytesIO(payload)) as image:
                if image.format != "JPEG":
                    raise DecodeError("response body is not a Pillow-recognized JPEG")
                width, height = image.size
                mode = image.mode
                if width <= 0 or height <= 0 or width * height > MAX_DECODED_PIXELS:
                    raise DecodeError("decoded JPEG dimensions exceed the safety limit")
                image.verify()
            with Image.open(io.BytesIO(payload)) as image:
                if image.format != "JPEG" or image.size != (width, height):
                    raise DecodeError("JPEG metadata changed between verify and decode")
                image.load()
                image.getpixel((width - 1, height - 1))
                if image.mode != mode:
                    raise DecodeError("JPEG mode changed during full decode")
    except DecodeError:
        raise
    except (
        UnidentifiedImageError,
        OSError,
        ValueError,
        SyntaxError,
        Image.DecompressionBombWarning,
        Image.DecompressionBombError,
    ) as exc:
        raise DecodeError(f"Pillow could not fully decode JPEG: {_safe_text(exc)}") from None
    finally:
        ImageFile.LOAD_TRUNCATED_IMAGES = previous_truncated_setting
    return DecodedJpeg(width=width, height=height, mode=mode)


def save_jpeg(path: str, payload: bytes) -> None:
    if not path:
        raise SaveError("snapshot save path must not be empty")
    flags = os.O_WRONLY | os.O_CREAT | os.O_EXCL | getattr(os, "O_CLOEXEC", 0)
    flags |= getattr(os, "O_NOFOLLOW", 0)
    fd: Optional[int] = None
    created = False
    try:
        fd = os.open(path, flags, 0o600)
        created = True
        with os.fdopen(fd, "wb") as output:
            fd = None
            output.write(payload)
            output.flush()
            os.fsync(output.fileno())
    except FileExistsError:
        raise SaveError("refusing to overwrite the requested snapshot output path") from None
    except OSError as exc:
        if created:
            try:
                os.unlink(path)
            except OSError:
                pass
        raise SaveError(f"could not save snapshot: {_safe_text(exc)}") from None
    finally:
        if fd is not None:
            os.close(fd)


def _bounded_float(value: str) -> float:
    try:
        parsed = float(value)
    except ValueError:
        raise argparse.ArgumentTypeError("must be a number") from None
    if not 0.1 <= parsed <= 60.0:
        raise argparse.ArgumentTypeError("must be between 0.1 and 60 seconds")
    return parsed


def _bounded_body_size(value: str) -> int:
    try:
        parsed = int(value, 10)
    except ValueError:
        raise argparse.ArgumentTypeError("must be a decimal integer") from None
    if not 1 <= parsed <= MAX_ALLOWED_BODY_BYTES:
        raise argparse.ArgumentTypeError(
            f"must be between 1 and {MAX_ALLOWED_BODY_BYTES} bytes"
        )
    return parsed


def build_parser() -> argparse.ArgumentParser:
    parser = argparse.ArgumentParser(
        description=(
            "Authenticate a live or SD-readback JPEG and fully verify it with Pillow."
        )
    )
    parser.add_argument(
        "--url", required=True,
        help="IPv4 URL ending in /api/snapshot or /api/storage/latest"
    )
    parser.add_argument(
        "--connect-timeout", type=_bounded_float, default=5.0, metavar="SECONDS"
    )
    parser.add_argument(
        "--request-timeout", type=_bounded_float, default=10.0, metavar="SECONDS"
    )
    parser.add_argument(
        "--max-body-bytes",
        type=_bounded_body_size,
        default=DEFAULT_MAX_BODY_BYTES,
        metavar="BYTES",
    )
    parser.add_argument(
        "--save",
        metavar="PATH",
        help="explicitly save the verified JPEG; an existing path is never overwritten",
    )
    return parser


def main(argv: Optional[Sequence[str]] = None) -> int:
    _disable_core_dumps()
    args = build_parser().parse_args(argv)
    auth_key = ""
    try:
        endpoint = parse_snapshot_url(args.url)
        auth_key = prompt_auth_key()
        snapshot = fetch_snapshot(
            endpoint,
            auth_key,
            args.connect_timeout,
            args.request_timeout,
            args.max_body_bytes,
        )
        auth_key = ""
        decoded = decode_jpeg(snapshot.body)
        if args.save is not None:
            save_jpeg(args.save, snapshot.body)
        print("JPEG verification succeeded")
        print(f"resource={'sd_readback' if endpoint.path == STORAGE_PATH else 'live_snapshot'}")
        print(f"url={endpoint.url}")
        print(f"http_status={snapshot.status} content_type={snapshot.content_type}")
        print(f"body_bytes={len(snapshot.body)} sha256={hashlib.sha256(snapshot.body).hexdigest()}")
        print(f"decoded_width={decoded.width} decoded_height={decoded.height} mode={decoded.mode}")
        if args.save is not None:
            print(f"saved={_safe_text(args.save)}")
        return 0
    except ProbeError as exc:
        print(f"JPEG verification failed: {_safe_text(exc)}", file=sys.stderr)
        return exc.exit_code
    except KeyboardInterrupt:
        print("JPEG verification interrupted", file=sys.stderr)
        return 130
    except Exception:
        print("JPEG verification failed: unexpected internal error", file=sys.stderr)
        return 70
    finally:
        auth_key = ""


if __name__ == "__main__":
    sys.exit(main())
