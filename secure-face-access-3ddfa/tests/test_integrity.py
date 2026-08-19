from __future__ import annotations

import hashlib
from pathlib import Path

import pytest

from face_access.integrity import (
    ChecksumError,
    ChecksumStatus,
    load_checksum_manifest,
    require_pinned_files,
    verify_checksum_manifest,
)


def _write_file(path: Path, payload: bytes) -> str:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(payload)
    return hashlib.sha256(payload).hexdigest()


def test_load_checksum_manifest_skips_comments_and_blank_lines(tmp_path: Path) -> None:
    manifest = tmp_path / "checksums.sha256"
    manifest.write_text(
        "# provenance note\n"
        "\n"
        f"{'a' * 64}  models/one.onnx\n"
        f"{'b' * 64}  models/two.onnx\n",
        encoding="utf-8",
    )

    entries = load_checksum_manifest(manifest)

    assert entries == {
        Path("models/one.onnx"): "a" * 64,
        Path("models/two.onnx"): "b" * 64,
    }


def test_load_checksum_manifest_rejects_malformed_digest(tmp_path: Path) -> None:
    manifest = tmp_path / "checksums.sha256"
    manifest.write_text("not-a-digest  models/one.onnx\n", encoding="utf-8")

    with pytest.raises(ValueError, match="sha256"):
        load_checksum_manifest(manifest)


def test_verify_checksum_manifest_marks_matching_file_as_ok(tmp_path: Path) -> None:
    digest = _write_file(tmp_path / "models" / "one.onnx", b"weights")
    manifest = tmp_path / "checksums.sha256"
    manifest.write_text(f"{digest}  models/one.onnx\n", encoding="utf-8")

    results = verify_checksum_manifest(manifest, root=tmp_path)

    assert [item.status for item in results] == [ChecksumStatus.OK]


def test_verify_checksum_manifest_detects_tampered_file(tmp_path: Path) -> None:
    digest = _write_file(tmp_path / "models" / "one.onnx", b"weights")
    (tmp_path / "models" / "one.onnx").write_bytes(b"backdoored")
    manifest = tmp_path / "checksums.sha256"
    manifest.write_text(f"{digest}  models/one.onnx\n", encoding="utf-8")

    results = verify_checksum_manifest(manifest, root=tmp_path)

    assert [item.status for item in results] == [ChecksumStatus.MISMATCH]


def test_verify_checksum_manifest_reports_missing_file(tmp_path: Path) -> None:
    manifest = tmp_path / "checksums.sha256"
    manifest.write_text(f"{'c' * 64}  models/absent.onnx\n", encoding="utf-8")

    results = verify_checksum_manifest(manifest, root=tmp_path)

    assert [item.status for item in results] == [ChecksumStatus.MISSING]


def test_verify_checksum_manifest_can_require_every_entry_present(tmp_path: Path) -> None:
    digest = _write_file(tmp_path / "models" / "one.onnx", b"weights")
    manifest = tmp_path / "checksums.sha256"
    manifest.write_text(
        f"{digest}  models/one.onnx\n{'d' * 64}  models/absent.onnx\n", encoding="utf-8"
    )

    results = verify_checksum_manifest(manifest, root=tmp_path)
    statuses = {item.path.name: item.status for item in results}

    assert statuses == {"one.onnx": ChecksumStatus.OK, "absent.onnx": ChecksumStatus.MISSING}


def test_load_checksum_manifest_rejects_absolute_paths(tmp_path: Path) -> None:
    """An absolute entry silently replaces the root when joined, escaping the project."""
    manifest = tmp_path / "checksums.sha256"
    manifest.write_text(f"{'a' * 64}  /etc/shadow\n", encoding="utf-8")

    with pytest.raises(ValueError, match="outside"):
        load_checksum_manifest(manifest)


def test_load_checksum_manifest_rejects_parent_directory_escapes(tmp_path: Path) -> None:
    manifest = tmp_path / "checksums.sha256"
    manifest.write_text(f"{'a' * 64}  ../../etc/shadow\n", encoding="utf-8")

    with pytest.raises(ValueError, match="outside"):
        load_checksum_manifest(manifest)


def test_require_pinned_files_accepts_matching_weights(tmp_path: Path) -> None:
    target = tmp_path / "models" / "one.onnx"
    digest = _write_file(target, b"weights")
    manifest = tmp_path / "checksums.sha256"
    manifest.write_text(f"{digest}  models/one.onnx\n", encoding="utf-8")

    require_pinned_files([target], manifest_path=manifest, root=tmp_path)


def test_require_pinned_files_rejects_tampered_weights(tmp_path: Path) -> None:
    target = tmp_path / "models" / "one.onnx"
    digest = _write_file(target, b"weights")
    target.write_bytes(b"backdoored")
    manifest = tmp_path / "checksums.sha256"
    manifest.write_text(f"{digest}  models/one.onnx\n", encoding="utf-8")

    with pytest.raises(ChecksumError, match="does not match"):
        require_pinned_files([target], manifest_path=manifest, root=tmp_path)


def test_require_pinned_files_rejects_unpinned_weights(tmp_path: Path) -> None:
    """A weight with no pinned digest must fail closed, not be waved through."""
    target = tmp_path / "models" / "rogue.onnx"
    _write_file(target, b"weights")
    manifest = tmp_path / "checksums.sha256"
    manifest.write_text(f"{'a' * 64}  models/one.onnx\n", encoding="utf-8")

    with pytest.raises(ChecksumError, match="no pinned digest"):
        require_pinned_files([target], manifest_path=manifest, root=tmp_path)


def test_require_pinned_files_rejects_missing_manifest(tmp_path: Path) -> None:
    target = tmp_path / "models" / "one.onnx"
    _write_file(target, b"weights")

    with pytest.raises(ChecksumError, match="manifest"):
        require_pinned_files(
            [target], manifest_path=tmp_path / "absent.sha256", root=tmp_path
        )
