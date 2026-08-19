from __future__ import annotations

from .config import AppConfig
from .crypto import TemplateCipher, load_master_key
from .database import Database
from .permissions import (
    create_private_file,
    require_private_permissions,
    sqlite_file_path,
)
from .repository import FaceRepository


def build_database(config: AppConfig) -> Database:
    sqlite_path = sqlite_file_path(config.database.url)
    if sqlite_path is not None:
        # Create and check the file before SQLAlchemy touches it. Hardening afterwards
        # would leave the biometric database world-readable for the duration of the
        # schema DDL, and permanently so if the process died in that window.
        create_private_file(sqlite_path)
        require_private_permissions(sqlite_path, description="database file")
    database = Database(config.database.url)
    database.create_schema()
    return database


def build_repository(config: AppConfig) -> FaceRepository:
    key = load_master_key(
        config.security.master_key_file,
        require_private_permissions=config.security.require_private_key_permissions,
    )
    return FaceRepository(build_database(config), TemplateCipher(key))
