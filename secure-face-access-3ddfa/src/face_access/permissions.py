from __future__ import annotations

import logging
import os
import stat
from pathlib import Path

_LOGGER = logging.getLogger(__name__)

_PRIVATE_MODE = 0o600
_GROUP_AND_OTHER_BITS = 0o077


def require_private_permissions(path: Path, *, description: str = "file") -> None:
    """Reject anything but a regular file owned by this user and readable only by them.

    Mode bits alone are not enough. A 0600 file owned by someone else is an
    attacker-planted file, and a symlink with tight permissions still hands control
    of the real target to whoever created the link, so both are refused here rather
    than dereferenced.
    """
    target = path.expanduser()
    try:
        status = os.lstat(target)
    except FileNotFoundError:
        raise FileNotFoundError(f"{description} does not exist: {target}") from None

    if stat.S_ISLNK(status.st_mode):
        raise PermissionError(
            f"{description} must not be a symlink, because its target can be redirected "
            f"by whoever owns the link: {target}"
        )
    if not stat.S_ISREG(status.st_mode):
        raise FileNotFoundError(f"{description} is not a regular file: {target}")

    if os.name != "posix":
        _LOGGER.warning(
            "cannot enforce owner-only permissions for %s on this platform (os.name=%s); "
            "protect it with platform ACLs instead",
            target,
            os.name,
        )
        return

    if status.st_uid != os.getuid():
        raise PermissionError(
            f"{description} is owned by uid {status.st_uid}, not by the user running this "
            f"process (uid {os.getuid()}): {target}"
        )
    mode = status.st_mode & 0o777
    if mode & _GROUP_AND_OTHER_BITS:
        raise PermissionError(
            f"{description} permissions must be 0600 or stricter, found {mode:04o}: {target}"
        )


def create_private_file(path: Path) -> None:
    """Create `path` as an empty owner-only file, leaving any existing file untouched.

    Creating the file before handing it to a library closes the window in which the
    library would create it with umask-derived permissions. An existing file is
    deliberately not re-hardened: silently widening then narrowing its mode would hide
    the fact that it was already exposed, so `require_private_permissions` is left to
    surface that.
    """
    target = path.expanduser()
    target.parent.mkdir(parents=True, exist_ok=True)
    try:
        descriptor = os.open(target, os.O_CREAT | os.O_EXCL | os.O_WRONLY, _PRIVATE_MODE)
    except FileExistsError:
        return
    os.close(descriptor)


def sqlite_file_path(url: str) -> Path | None:
    """Return the on-disk path backing a SQLAlchemy SQLite URL, or None when there is none."""
    scheme, separator, remainder = url.partition("://")
    if not separator or scheme.split("+", 1)[0] != "sqlite":
        return None
    database = remainder.removeprefix("/")
    database = database.split("?", 1)[0]
    if not database or database == ":memory:":
        return None
    return Path(database)
