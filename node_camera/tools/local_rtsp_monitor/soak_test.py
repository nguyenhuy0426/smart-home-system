#!/usr/bin/env python3
"""Bounded resource and independent MJPEG decode soak for the local monitor."""

from __future__ import annotations

import argparse
import hashlib
import http.client
import io
import json
import os
import threading
import time
from typing import Dict, Optional

from PIL import Image


MAX_JPEG_BYTES = 1024 * 1024


def _bounded_int(name: str, minimum: int, maximum: int):
    def parse(value: str) -> int:
        try:
            parsed = int(value, 10)
        except ValueError:
            raise argparse.ArgumentTypeError(f"{name} must be a decimal integer") from None
        if not minimum <= parsed <= maximum:
            raise argparse.ArgumentTypeError(
                f"{name} must be in the range {minimum}..{maximum}"
            )
        return parsed

    return parse


class MjpegReader:
    def __init__(self, host: str, port: int) -> None:
        self._host = host
        self._port = port
        self._stop = threading.Event()
        self._lock = threading.Lock()
        self._connection: Optional[http.client.HTTPConnection] = None
        self._frames = 0
        self._hashes = set()
        self._errors = []
        self._last_sequence = 0
        self._thread = threading.Thread(
            target=self._run, name="soak-mjpeg-reader", daemon=True
        )

    @staticmethod
    def _read_exact(stream, count: int) -> bytes:
        data = bytearray()
        while len(data) < count:
            chunk = stream.read(count - len(data))
            if not chunk:
                raise RuntimeError("MJPEG connection ended mid-frame")
            data.extend(chunk)
        return bytes(data)

    def start(self) -> None:
        self._thread.start()

    def _run(self) -> None:
        connection = http.client.HTTPConnection(self._host, self._port, timeout=5)
        self._connection = connection
        try:
            connection.request("GET", "/stream.mjpg")
            response = connection.getresponse()
            if response.status != 200:
                raise RuntimeError(f"MJPEG returned HTTP {response.status}")
            if (
                response.getheader("Content-Type")
                != "multipart/x-mixed-replace; boundary=frame"
            ):
                raise RuntimeError("MJPEG Content-Type is invalid")
            while not self._stop.is_set():
                if response.fp.readline() != b"--frame\r\n":
                    raise RuntimeError("MJPEG boundary is invalid")
                headers: Dict[str, str] = {}
                while True:
                    line = response.fp.readline()
                    if line == b"\r\n":
                        break
                    name, value = line.decode("ascii").split(":", 1)
                    headers[name.lower()] = value.strip()
                if headers.get("content-type") != "image/jpeg":
                    raise RuntimeError("MJPEG part is not image/jpeg")
                length = int(headers["content-length"])
                if not 4 <= length <= MAX_JPEG_BYTES:
                    raise RuntimeError("MJPEG part length exceeded the safety bound")
                payload = self._read_exact(response.fp, length)
                if self._read_exact(response.fp, 2) != b"\r\n":
                    raise RuntimeError("MJPEG part terminator is missing")
                with Image.open(io.BytesIO(payload)) as image:
                    if image.format != "JPEG" or image.size != (640, 480):
                        raise RuntimeError("MJPEG JPEG metadata mismatch")
                    image.load()
                    image.convert("RGB").getpixel((639, 479))
                with self._lock:
                    self._frames += 1
                    self._hashes.add(hashlib.sha256(payload).digest())
                    self._last_sequence = int(headers["x-frame-sequence"])
        except Exception as exc:
            if not self._stop.is_set():
                with self._lock:
                    self._errors.append(str(exc))
        finally:
            connection.close()

    def snapshot(self) -> Dict[str, object]:
        with self._lock:
            return {
                "frames": self._frames,
                "unique_hashes": len(self._hashes),
                "errors": tuple(self._errors),
                "last_sequence": self._last_sequence,
            }

    def close(self) -> None:
        self._stop.set()
        if self._connection is not None:
            self._connection.close()
        self._thread.join(timeout=5)


def get_status(host: str, port: int) -> Dict[str, object]:
    connection = http.client.HTTPConnection(host, port, timeout=3)
    connection.request("GET", "/api/status")
    response = connection.getresponse()
    if response.status != 200:
        raise RuntimeError(f"status endpoint returned HTTP {response.status}")
    payload = json.loads(response.read())
    connection.close()
    return payload


def process_metrics(pid: int) -> Dict[str, int]:
    values: Dict[str, int] = {}
    with open(f"/proc/{pid}/status", "r", encoding="ascii") as source:
        for line in source:
            name, _, value = line.partition(":")
            if name in {"VmRSS", "VmSize", "VmData", "Threads"}:
                values[name] = int(value.strip().split()[0])
    descriptors = os.listdir(f"/proc/{pid}/fd")
    socket_count = 0
    for descriptor in descriptors:
        try:
            if os.readlink(f"/proc/{pid}/fd/{descriptor}").startswith("socket:"):
                socket_count += 1
        except FileNotFoundError:
            pass
    values["FDs"] = len(descriptors)
    values["Sockets"] = socket_count
    return values


def run(args: argparse.Namespace) -> int:
    reader = MjpegReader(args.host, args.port)
    reader.start()
    samples = []
    try:
        ready_deadline = time.monotonic() + 15
        while time.monotonic() < ready_deadline:
            live = get_status(args.host, args.port)
            reader_status = reader.snapshot()
            if live["connection_state"] == "streaming" and reader_status["frames"]:
                break
            if reader_status["errors"]:
                raise RuntimeError(
                    "MJPEG reader failed before soak: " + str(reader_status["errors"][0])
                )
            time.sleep(0.2)
        else:
            raise RuntimeError("monitor did not become ready for soak")

        started = time.monotonic()
        sample_count = args.duration // args.interval
        for sample_index in range(sample_count + 1):
            target = started + sample_index * args.interval
            while time.monotonic() < target:
                time.sleep(min(1.0, target - time.monotonic()))
            status = get_status(args.host, args.port)
            process = process_metrics(args.pid)
            reader_status = reader.snapshot()
            sample = {
                "sample": sample_index,
                "elapsed_seconds": round(time.monotonic() - started, 1),
                "rss_kib": process["VmRSS"],
                "vmsize_kib": process["VmSize"],
                "vmdata_kib": process["VmData"],
                "threads": process["Threads"],
                "fds": process["FDs"],
                "sockets": process["Sockets"],
                "ingest_frames": status["frame_count"],
                "decoded_mjpeg_frames": reader_status["frames"],
                "unique_mjpeg_hashes": reader_status["unique_hashes"],
                "fps": status["measured_fps"],
                "last_frame_age": status["last_frame_age_seconds"],
                "pipelines": status["active_ingest_pipelines"],
                "pipeline_high_water": status["ingest_pipeline_high_water"],
                "mjpeg_clients": status["mjpeg_clients"],
                "latest_slots": status["latest_frame_slots"],
                "latest_bytes": status["latest_frame_storage_bytes"],
                "rtsp_sessions": status["rtsp_sessions_started"],
                "last_error": status["last_error"],
                "reader_errors": reader_status["errors"],
            }
            samples.append(sample)
            print("SOAK_SAMPLE " + json.dumps(sample, sort_keys=True), flush=True)
    finally:
        reader.close()

    cleanup_deadline = time.monotonic() + 6
    final_status = get_status(args.host, args.port)
    while final_status["mjpeg_clients"] != 0 and time.monotonic() < cleanup_deadline:
        time.sleep(0.2)
        final_status = get_status(args.host, args.port)

    rss_values = [sample["rss_kib"] for sample in samples]
    thread_values = [sample["threads"] for sample in samples]
    fd_values = [sample["fds"] for sample in samples]
    socket_values = [sample["sockets"] for sample in samples]
    mean_x = sum(sample["elapsed_seconds"] for sample in samples) / len(samples)
    mean_y = sum(rss_values) / len(rss_values)
    denominator = sum(
        (sample["elapsed_seconds"] - mean_x) ** 2 for sample in samples
    )
    slope = (
        sum(
            (sample["elapsed_seconds"] - mean_x)
            * (sample["rss_kib"] - mean_y)
            for sample in samples
        )
        / denominator
        if denominator
        else 0.0
    )
    final_reader = reader.snapshot()
    result = {
        "elapsed_seconds": round(samples[-1]["elapsed_seconds"], 1),
        "ingest_frame_delta": samples[-1]["ingest_frames"]
        - samples[0]["ingest_frames"],
        "decoded_mjpeg_frames": final_reader["frames"],
        "unique_mjpeg_hashes": final_reader["unique_hashes"],
        "rss_start_kib": rss_values[0],
        "rss_final_kib": rss_values[-1],
        "rss_min_kib": min(rss_values),
        "rss_max_kib": max(rss_values),
        "rss_linear_slope_kib_per_second": round(slope, 4),
        "threads_min": min(thread_values),
        "threads_max": max(thread_values),
        "fds_min": min(fd_values),
        "fds_max": max(fd_values),
        "sockets_min": min(socket_values),
        "sockets_max": max(socket_values),
        "pipeline_high_water": final_status["ingest_pipeline_high_water"],
        "mjpeg_clients_after_close": final_status["mjpeg_clients"],
        "last_error": final_status["last_error"],
        "reader_errors": final_reader["errors"],
        "connection_state": final_status["connection_state"],
    }
    print("SOAK_RESULT " + json.dumps(result, sort_keys=True), flush=True)
    passed = (
        result["elapsed_seconds"] >= args.duration
        and result["ingest_frame_delta"] > 0
        and result["decoded_mjpeg_frames"] > 0
        and not result["reader_errors"]
        and result["pipeline_high_water"] == 1
        and result["mjpeg_clients_after_close"] == 0
        and result["last_error"] is None
        and result["connection_state"] == "streaming"
    )
    return 0 if passed else 1


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--pid", required=True, type=_bounded_int("pid", 1, 4_194_304))
    parser.add_argument("--host", default="127.0.0.1")
    parser.add_argument("--port", type=_bounded_int("port", 1024, 65535), default=8088)
    parser.add_argument(
        "--duration",
        type=_bounded_int("duration", 60, 3600),
        default=600,
        help="soak duration in seconds",
    )
    parser.add_argument(
        "--interval",
        type=_bounded_int("interval", 10, 300),
        default=60,
        help="resource sample interval in seconds",
    )
    args = parser.parse_args()
    if args.duration % args.interval != 0:
        parser.error("--duration must be divisible by --interval")
    try:
        return run(args)
    except KeyboardInterrupt:
        return 130
    except (OSError, RuntimeError, ValueError) as exc:
        print(f"soak failed: {exc}", flush=True)
        return 1


if __name__ == "__main__":
    raise SystemExit(main())
