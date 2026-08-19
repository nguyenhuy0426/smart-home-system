from __future__ import annotations

import argparse
import hashlib
import os
import sys
from collections.abc import Iterable, Sequence
from dataclasses import dataclass
from enum import Enum
from pathlib import Path

_DIGEST_CHARACTERS = 64
_DIGEST_ALPHABET = frozenset("0123456789abcdef")
_READ_CHUNK_BYTES = 1024 * 1024


class ChecksumError(RuntimeError):
    """Raised when a pinned artifact is missing, unpinned, or fails its digest check."""


class ChecksumStatus(str, Enum):
    OK = "ok"
    MISMATCH = "mismatch"
    MISSING = "missing"


@dataclass(frozen=True, slots=True)
class ChecksumResult:
    path: Path
    status: ChecksumStatus
    expected: str
    actual: str | None


def load_checksum_manifest(path: Path) -> dict[Path, str]:
    """Parse a sha256sum-style manifest whose paths are relative to a project root."""
    entries: dict[Path, str] = {}
    for number, line in enumerate(path.read_text(encoding="utf-8").splitlines(), start=1):
        stripped = line.strip()
        if not stripped or stripped.startswith("#"):
            continue
        digest, separator, name = stripped.partition(" ")
        target = name.strip().lstrip("*")
        if not separator or not target:
            raise ValueError(f"malformed manifest line {number}: {stripped}")
        normalized = digest.lower()
        if len(normalized) != _DIGEST_CHARACTERS or not set(normalized) <= _DIGEST_ALPHABET:
            raise ValueError(f"line {number} does not start with a sha256 digest: {stripped}")
        relative = Path(target)
        # An absolute entry replaces the root entirely when joined, and `..` walks out
        # of it, so either one would let a manifest reach — and with --delete-on-mismatch,
        # remove — files anywhere on the host.
        if relative.is_absolute() or os.path.pardir in relative.parts:
            raise ValueError(f"line {number} points outside the project root: {stripped}")
        entries[relative] = normalized
    return entries


def file_digest(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as handle:
        for chunk in iter(lambda: handle.read(_READ_CHUNK_BYTES), b""):
            digest.update(chunk)
    return digest.hexdigest()


def verify_checksum_manifest(manifest_path: Path, *, root: Path) -> list[ChecksumResult]:
    results: list[ChecksumResult] = []
    for relative, expected in load_checksum_manifest(manifest_path).items():
        target = (root / relative).expanduser()
        if not target.is_file():
            results.append(ChecksumResult(relative, ChecksumStatus.MISSING, expected, None))
            continue
        actual = file_digest(target)
        status = ChecksumStatus.OK if actual == expected else ChecksumStatus.MISMATCH
        results.append(ChecksumResult(relative, status, expected, actual))
    return results


def require_pinned_files(
    paths: Iterable[Path], *, manifest_path: Path, root: Path
) -> None:
    """Raise ChecksumError unless every path matches the digest pinned for it.

    This runs on the model-load path, not just at download time: a weight can be
    swapped any time after bootstrap by a volume remount, a reused cache directory,
    or a compromised host. A file with no pinned digest fails closed rather than
    being waved through.
    """
    manifest = manifest_path.expanduser()
    if not manifest.is_file():
        raise ChecksumError(f"checksum manifest is missing: {manifest}")

    resolved_root = root.expanduser().resolve()
    pinned = {
        (resolved_root / relative).resolve(): digest
        for relative, digest in load_checksum_manifest(manifest).items()
    }

    for path in paths:
        target = path.expanduser().resolve()
        expected = pinned.get(target)
        if expected is None:
            raise ChecksumError(f"no pinned digest for {target} in {manifest}")
        if not target.is_file():
            raise ChecksumError(f"pinned file is missing: {target}")
        actual = file_digest(target)
        if actual != expected:
            raise ChecksumError(
                f"{target} does not match its pinned digest "
                f"(expected {expected}, found {actual})"
            )


def main(argv: Sequence[str] | None = None) -> int:
    parser = argparse.ArgumentParser(
        prog="python -m face_access.integrity",
        description="Verify model weights against pinned SHA-256 digests.",
    )
    parser.add_argument("--manifest", default="models/checksums.sha256")
    parser.add_argument("--root", default=".")
    parser.add_argument("--allow-missing", action="store_true")
    parser.add_argument(
        "--delete-on-mismatch",
        action="store_true",
        help="remove files whose digest does not match so a tampered weight is never reused",
    )
    args = parser.parse_args(argv)

    root = Path(args.root).expanduser().resolve()
    results = verify_checksum_manifest(Path(args.manifest).expanduser().resolve(), root=root)
    failed = False
    for result in results:
        if result.status is ChecksumStatus.OK:
            print(f"ok       {result.path}")
            continue
        if result.status is ChecksumStatus.MISSING:
            print(f"missing  {result.path}", file=sys.stderr)
            failed = failed or not args.allow_missing
            continue
        print(f"MISMATCH {result.path}", file=sys.stderr)
        print(f"  expected {result.expected}", file=sys.stderr)
        print(f"  actual   {result.actual}", file=sys.stderr)
        if args.delete_on_mismatch:
            (root / result.path).unlink(missing_ok=True)
            print(f"  removed  {result.path}", file=sys.stderr)
        failed = True
    return 1 if failed else 0


if __name__ == "__main__":
    raise SystemExit(main())
