#!/usr/bin/env python3
"""Fail-closed integrity, contract, and zero-vector smoke gate for face assets."""

from __future__ import annotations

import hashlib
import json
import sys
from pathlib import Path

import numpy as np
import onnxruntime as ort

ROOT = Path(__file__).resolve().parents[1]
FACE = ROOT / "models" / "face"
MANIFEST = FACE / "MODEL_MANIFEST.json"


def sha256(path: Path) -> str:
    digest = hashlib.sha256()
    with path.open("rb") as handle:
        for chunk in iter(lambda: handle.read(1024 * 1024), b""):
            digest.update(chunk)
    return digest.hexdigest()


def require(condition: bool, message: str) -> None:
    if not condition:
        raise RuntimeError(message)


def session(path: Path) -> ort.InferenceSession:
    options = ort.SessionOptions()
    options.log_severity_level = 3
    options.intra_op_num_threads = 2
    options.inter_op_num_threads = 1
    return ort.InferenceSession(str(path), options, providers=["CPUExecutionProvider"])


def main() -> int:
    manifest = json.loads(MANIFEST.read_text(encoding="utf-8"))
    require(manifest["schema_version"] == 2, "unknown manifest schema")
    models = manifest["models"]
    require([item["role"] for item in models] == ["detector", "recognizer", "pad_v1se", "pad_v2"],
            "model order/roles changed")
    hashes: list[bytes] = []
    for item in models:
        model = FACE / item["file"]
        license_path = FACE / item["license_file"]
        require(model.is_file(), f"missing model: {model.name}")
        require(license_path.is_file() and license_path.stat().st_size > 0,
                f"missing license: {license_path}")
        actual = sha256(model)
        require(actual == item["sha256"], f"hash mismatch: {model.name}")
        hashes.append(bytes.fromhex(actual))
    model_set_hash = hashlib.sha256(b"".join(hashes)).hexdigest()
    require(model_set_hash == manifest["model_set_hash_sha256"], "model-set hash mismatch")

    detector = session(FACE / models[0]["file"])
    require([(i.name, i.type) for i in detector.get_inputs()] == [("input", "tensor(float)")],
            "YuNet input contract")
    detector_outputs = detector.run(None, {"input": np.zeros((1, 3, 128, 160), np.float32)})
    require([list(value.shape) for value in detector_outputs] == [
        [1,320,1],[1,80,1],[1,20,1],[1,320,1],[1,80,1],[1,20,1],
        [1,320,4],[1,80,4],[1,20,4],[1,320,10],[1,80,10],[1,20,10]],
        "YuNet 160x128 output contract")

    recognizer = session(FACE / models[1]["file"])
    require([i.name for i in recognizer.get_inputs()] == ["input.1"], "recognizer input name mismatch")
    require(list(recognizer.get_inputs()[0].shape[1:]) == [3, 112, 112], "recognizer input shape mismatch")
    require([o.name for o in recognizer.get_outputs()] == ["516"], "recognizer output name mismatch")
    require(recognizer.get_outputs()[0].shape == [1, 512], "recognizer output shape mismatch")

    for index, expected_scale in ((2, 4.0), (3, 2.7)):
        pad_session = session(FACE / models[index]["file"])
        require([i.name for i in pad_session.get_inputs()] == ["input"], f"{models[index]['id']} input name mismatch")
        require(list(pad_session.get_inputs()[0].shape[1:]) == [3, 80, 80], f"{models[index]['id']} input shape mismatch")
        require([o.name for o in pad_session.get_outputs()] == ["output"], f"{models[index]['id']} output name mismatch")
        require(list(pad_session.get_outputs()[0].shape[1:]) == [3], f"{models[index]['id']} output shape mismatch")
        require(models[index]["input"]["crop_scale"] == expected_scale, f"{models[index]['id']} crop_scale mismatch")

    calibration = manifest["calibration"]
    if manifest["face_unlock_enabled"]:
        require(calibration["status"] == "passed", "unlock enabled without calibration")
        require(calibration["measured_apcer"] <= calibration["apcer_max"], "APCER gate")
        require(calibration["measured_bpcer"] <= calibration["bpcer_max"], "BPCER gate")
        require(calibration["pad_threshold"] is not None, "missing PAD threshold")
        require(calibration["identity_threshold"] is not None, "missing identity threshold")
    else:
        require(calibration["status"] != "passed" or manifest["disabled_reason"],
                "disabled gate lacks reason")
    print(json.dumps({"status": "PASS", "model_set_hash": model_set_hash,
                      "face_unlock_enabled": manifest["face_unlock_enabled"]}, sort_keys=True))
    return 0


if __name__ == "__main__":
    try:
        raise SystemExit(main())
    except Exception as error:
        print(f"FACE_MODEL_GATE_FAIL: {error}", file=sys.stderr)
        raise SystemExit(1)
