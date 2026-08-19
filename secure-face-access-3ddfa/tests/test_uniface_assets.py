from __future__ import annotations

from pathlib import Path

from face_access.uniface_vision import validate_uniface_assets


def test_validate_uniface_assets_reports_missing_files(tmp_path: Path) -> None:
    missing = validate_uniface_assets(
        tmp_path, ["retinaface_mnet025.onnx", "headpose_mobilenetv2.onnx"]
    )
    assert any(path.endswith("retinaface_mnet025.onnx") for path in missing)
    assert any(path.endswith("headpose_mobilenetv2.onnx") for path in missing)


def test_validate_uniface_assets_skips_present_files(tmp_path: Path) -> None:
    (tmp_path / "retinaface_mnet025.onnx").write_bytes(b"stub")

    missing = validate_uniface_assets(
        tmp_path, ["retinaface_mnet025.onnx", "headpose_mobilenetv2.onnx"]
    )

    assert missing == [str((tmp_path / "headpose_mobilenetv2.onnx").resolve())]
