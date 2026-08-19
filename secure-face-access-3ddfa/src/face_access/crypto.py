from __future__ import annotations

import base64
import os
from dataclasses import dataclass
from pathlib import Path

import numpy as np
from cryptography.hazmat.primitives.ciphers.aead import AESGCM

from . import permissions

_NONCE_BYTES = 12
_KEY_BYTES = 32


@dataclass(frozen=True, slots=True)
class EncryptedTemplate:
    ciphertext: bytes
    template_nonce: bytes
    wrapped_dek: bytes
    wrap_nonce: bytes
    dimension: int

    def __post_init__(self) -> None:
        if len(self.template_nonce) != _NONCE_BYTES or len(self.wrap_nonce) != _NONCE_BYTES:
            raise ValueError("AES-GCM nonces must be exactly 12 bytes")
        if self.dimension <= 0:
            raise ValueError("embedding dimension must be positive")


def decode_master_key(encoded: str) -> bytes:
    try:
        key = base64.urlsafe_b64decode(encoded.strip().encode("ascii"))
    except Exception as exc:
        raise ValueError("master key must be URL-safe base64") from exc
    if len(key) != _KEY_BYTES:
        raise ValueError("master key must decode to exactly 32 bytes")
    return key


def load_master_key(path: Path, *, require_private_permissions: bool = True) -> bytes:
    resolved = path.expanduser().resolve()
    if not resolved.is_file():
        raise FileNotFoundError(f"master key file does not exist: {resolved}")
    if require_private_permissions:
        permissions.require_private_permissions(resolved, description="master key file")
    return decode_master_key(resolved.read_text(encoding="utf-8"))


def generate_master_key_file(path: Path, *, overwrite: bool = False) -> None:
    resolved = path.expanduser().resolve()
    if resolved.exists() and not overwrite:
        raise FileExistsError(f"refusing to overwrite existing key: {resolved}")
    resolved.parent.mkdir(parents=True, exist_ok=True)
    encoded = base64.urlsafe_b64encode(os.urandom(_KEY_BYTES)).decode("ascii")
    flags = os.O_WRONLY | os.O_CREAT | (os.O_TRUNC if overwrite else os.O_EXCL)
    fd = os.open(resolved, flags, 0o600)
    try:
        with os.fdopen(fd, "w", encoding="utf-8") as handle:
            handle.write(encoded + "\n")
    except Exception:
        try:
            resolved.unlink(missing_ok=True)
        finally:
            raise


class TemplateCipher:
    def __init__(self, master_key: bytes) -> None:
        if len(master_key) != _KEY_BYTES:
            raise ValueError("master key must be exactly 32 bytes")
        self._master = AESGCM(master_key)

    def encrypt(self, embedding: np.ndarray, *, aad: bytes) -> EncryptedTemplate:
        vector = np.asarray(embedding, dtype=np.float32)
        if vector.ndim != 1 or vector.size == 0:
            raise ValueError("embedding must be a non-empty one-dimensional vector")
        if not np.all(np.isfinite(vector)):
            raise ValueError("embedding must contain only finite values")

        dek = os.urandom(_KEY_BYTES)
        template_nonce = os.urandom(_NONCE_BYTES)
        wrap_nonce = os.urandom(_NONCE_BYTES)
        ciphertext = AESGCM(dek).encrypt(template_nonce, vector.tobytes(order="C"), aad)
        wrapped_dek = self._master.encrypt(wrap_nonce, dek, aad)
        return EncryptedTemplate(
            ciphertext=ciphertext,
            template_nonce=template_nonce,
            wrapped_dek=wrapped_dek,
            wrap_nonce=wrap_nonce,
            dimension=int(vector.size),
        )

    def decrypt(self, encrypted: EncryptedTemplate, *, aad: bytes) -> np.ndarray:
        dek = self._master.decrypt(encrypted.wrap_nonce, encrypted.wrapped_dek, aad)
        plaintext = AESGCM(dek).decrypt(encrypted.template_nonce, encrypted.ciphertext, aad)
        expected_bytes = encrypted.dimension * np.dtype(np.float32).itemsize
        if len(plaintext) != expected_bytes:
            raise ValueError("decrypted template length does not match stored dimension")
        return np.frombuffer(plaintext, dtype=np.float32).copy()
