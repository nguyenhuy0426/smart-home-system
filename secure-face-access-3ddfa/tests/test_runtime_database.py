from __future__ import annotations

import os
from pathlib import Path
from unittest import mock

import pytest

from face_access.config import (
    AppConfig,
    AuthorizationConfig,
    CameraConfig,
    DatabaseConfig,
    RecognitionConfig,
    SecurityConfig,
    UniFaceConfig,
)
from face_access.database import Database
from face_access.runtime import build_database


def _config(database_url: str, tmp_path: Path) -> AppConfig:
    return AppConfig(
        camera=CameraConfig(source="0"),
        uniface=UniFaceConfig(cache_dir=tmp_path / "uniface_cache"),
        recognition=RecognitionConfig(model_path=tmp_path / "models" / "arcface_mnet.onnx"),
        security=SecurityConfig(master_key_file=tmp_path / "secrets" / "key.b64"),
        database=DatabaseConfig(url=database_url),
        authorization=AuthorizationConfig(),
    )


def test_build_database_creates_sqlite_file_with_owner_only_permissions(tmp_path: Path) -> None:
    db_path = tmp_path / "face_access.db"

    build_database(_config(f"sqlite:///{db_path}", tmp_path))

    assert db_path.is_file()
    assert db_path.stat().st_mode & 0o777 == 0o600


def test_build_database_rejects_existing_world_readable_sqlite_file(tmp_path: Path) -> None:
    db_path = tmp_path / "face_access.db"
    build_database(_config(f"sqlite:///{db_path}", tmp_path))
    os.chmod(db_path, 0o644)

    with pytest.raises(PermissionError, match="0600"):
        build_database(_config(f"sqlite:///{db_path}", tmp_path))


def test_build_database_hardens_sqlite_file_before_writing_any_schema(tmp_path: Path) -> None:
    """The file must never exist at umask-derived permissions, not even briefly.

    Hardening after create_schema leaves a window where another local user can read
    the biometric database, and a crash inside that window leaves it world-readable
    permanently.
    """
    db_path = tmp_path / "face_access.db"
    observed: list[int] = []
    original = Database.create_schema

    def spy(self: Database) -> None:
        observed.append(db_path.stat().st_mode & 0o777)
        original(self)

    with mock.patch.object(Database, "create_schema", spy):
        build_database(_config(f"sqlite:///{db_path}", tmp_path))

    assert observed == [0o600]


def test_build_database_rejects_sqlite_path_that_is_a_symlink(tmp_path: Path) -> None:
    real = tmp_path / "elsewhere.db"
    real.write_bytes(b"")
    os.chmod(real, 0o600)
    link = tmp_path / "face_access.db"
    link.symlink_to(real)

    with pytest.raises(PermissionError, match="symlink"):
        build_database(_config(f"sqlite:///{link}", tmp_path))


def test_build_database_skips_permission_enforcement_for_in_memory_url(tmp_path: Path) -> None:
    database = build_database(_config("sqlite://", tmp_path))

    with database.session() as session:
        assert session is not None
    assert list(tmp_path.glob("*.db")) == []
