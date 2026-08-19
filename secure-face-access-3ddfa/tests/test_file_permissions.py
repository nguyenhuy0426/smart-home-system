from __future__ import annotations

import os
from pathlib import Path

import pytest

from face_access.permissions import (
    create_private_file,
    require_private_permissions,
    sqlite_file_path,
)


def test_require_private_permissions_rejects_group_or_world_readable(tmp_path: Path) -> None:
    target = tmp_path / "loose.db"
    target.write_bytes(b"payload")
    os.chmod(target, 0o644)

    with pytest.raises(PermissionError, match="0600"):
        require_private_permissions(target)


def test_require_private_permissions_accepts_owner_only_file(tmp_path: Path) -> None:
    target = tmp_path / "tight.db"
    target.write_bytes(b"payload")
    os.chmod(target, 0o600)

    require_private_permissions(target)


def test_require_private_permissions_rejects_missing_file(tmp_path: Path) -> None:
    with pytest.raises(FileNotFoundError):
        require_private_permissions(tmp_path / "absent.db")


def test_create_private_file_creates_an_owner_only_file(tmp_path: Path) -> None:
    target = tmp_path / "nested" / "fresh.db"

    create_private_file(target)

    assert target.is_file()
    assert target.stat().st_mode & 0o777 == 0o600


def test_create_private_file_leaves_an_existing_file_untouched(tmp_path: Path) -> None:
    """Silently re-hardening would hide the fact that the file was already exposed."""
    target = tmp_path / "existing.db"
    target.write_bytes(b"payload")
    os.chmod(target, 0o644)

    create_private_file(target)

    assert target.read_bytes() == b"payload"
    assert target.stat().st_mode & 0o777 == 0o644


def test_require_private_permissions_rejects_file_owned_by_another_user(
    tmp_path: Path, monkeypatch: pytest.MonkeyPatch
) -> None:
    """A 0600 file owned by someone else is an attacker-planted file, not a private one."""
    target = tmp_path / "planted.b64"
    target.write_bytes(b"payload")
    os.chmod(target, 0o600)
    monkeypatch.setattr(os, "getuid", lambda: target.stat().st_uid + 1)

    with pytest.raises(PermissionError, match="owned"):
        require_private_permissions(target)


def test_require_private_permissions_rejects_symlink(tmp_path: Path) -> None:
    """Following a symlink would let an attacker redirect the key path elsewhere."""
    real = tmp_path / "elsewhere.b64"
    real.write_bytes(b"payload")
    os.chmod(real, 0o600)
    link = tmp_path / "master_key.b64"
    link.symlink_to(real)

    with pytest.raises(PermissionError, match="symlink"):
        require_private_permissions(link)


def test_sqlite_file_path_extracts_relative_and_absolute_locations() -> None:
    assert sqlite_file_path("sqlite:///data/face_access.db") == Path("data/face_access.db")
    assert sqlite_file_path("sqlite:////var/lib/face/access.db") == Path("/var/lib/face/access.db")
    assert sqlite_file_path("sqlite+pysqlite:///data/face_access.db") == Path("data/face_access.db")


def test_sqlite_file_path_returns_none_for_non_file_backed_urls() -> None:
    assert sqlite_file_path("sqlite://") is None
    assert sqlite_file_path("sqlite:///:memory:") is None
    assert sqlite_file_path("postgresql+psycopg://user:pw@127.0.0.1:5432/face") is None
