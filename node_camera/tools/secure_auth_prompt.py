#!/usr/bin/env python3
"""No-echo camera-key input shared by local provisioning helpers."""

from __future__ import annotations

import os
import re
import termios

AUTH_KEY_RE = re.compile(r"[0-9A-Fa-f]{64}")


class SecureInputError(RuntimeError):
    pass


def prompt_auth_key(label: str = "Camera authentication key") -> str:
    flags = os.O_RDWR | getattr(os, "O_NOCTTY", 0) | getattr(os, "O_CLOEXEC", 0)
    try:
        fd = os.open("/dev/tty", flags)
    except OSError:
        raise SecureInputError("a controlling terminal is required") from None
    original = None
    raw = bytearray()
    try:
        original = termios.tcgetattr(fd)
        hidden = original.copy()
        hidden[3] &= ~(termios.ECHO | termios.ECHONL)
        termios.tcsetattr(fd, termios.TCSAFLUSH, hidden)
        os.write(fd, f"{label} (64 hex characters): ".encode("ascii"))
        while True:
            value = os.read(fd, 1)
            if not value:
                raise SecureInputError("authentication input ended unexpectedly")
            if value in (b"\n", b"\r"):
                break
            if len(raw) >= 64:
                raise SecureInputError("authentication key must be exactly 64 hex characters")
            raw.extend(value)
        os.write(fd, b"\n")
        try:
            key = raw.decode("ascii")
        except UnicodeDecodeError:
            raise SecureInputError("authentication key must be hexadecimal") from None
        if AUTH_KEY_RE.fullmatch(key) is None:
            raise SecureInputError("authentication key must be exactly 64 hex characters")
        return key
    except (OSError, termios.error) as exc:
        raise SecureInputError(f"secure terminal input failed: {exc}") from None
    finally:
        for index in range(len(raw)):
            raw[index] = 0
        if original is not None:
            try:
                termios.tcsetattr(fd, termios.TCSAFLUSH, original)
            except (OSError, termios.error):
                pass
        os.close(fd)


def write_secret_to_tty(label: str, secret: str) -> None:
    flags = os.O_WRONLY | getattr(os, "O_NOCTTY", 0) | getattr(os, "O_CLOEXEC", 0)
    try:
        fd = os.open("/dev/tty", flags)
    except OSError:
        raise SecureInputError("a controlling terminal is required") from None
    try:
        os.write(fd, f"{label}: {secret}\n".encode("ascii"))
    finally:
        os.close(fd)
