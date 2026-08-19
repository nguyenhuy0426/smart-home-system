from __future__ import annotations

import base64
import os

import numpy as np
import pytest
from cryptography.exceptions import InvalidTag

from face_access.crypto import EncryptedTemplate, TemplateCipher, decode_master_key


def test_decode_master_key_requires_exactly_32_bytes() -> None:
    with pytest.raises(ValueError, match="32 bytes"):
        decode_master_key(base64.urlsafe_b64encode(b"too-short").decode())


def test_template_cipher_round_trip_and_aad_binding() -> None:
    cipher = TemplateCipher(os.urandom(32))
    vector = np.array([0.1, -0.2, 0.3, 0.4], dtype=np.float32)
    encrypted = cipher.encrypt(vector, aad=b"profile-1|sface|1")

    restored = cipher.decrypt(encrypted, aad=b"profile-1|sface|1")
    np.testing.assert_array_equal(restored, vector)

    with pytest.raises(InvalidTag):
        cipher.decrypt(encrypted, aad=b"profile-2|sface|1")


def test_encrypted_template_rejects_invalid_nonce_lengths() -> None:
    with pytest.raises(ValueError, match="12 bytes"):
        EncryptedTemplate(
            ciphertext=b"x",
            template_nonce=b"bad",
            wrapped_dek=b"x",
            wrap_nonce=b"0" * 12,
            dimension=1,
        )
