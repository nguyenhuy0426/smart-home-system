#!/usr/bin/env python3
"""Round-trip the vendored QR encoder through an independent decoder.

The gateway scans the node display with a camera, so "the encoder did not
abort" is not enough: the matrix has to be readable by a real QR decoder.
This drives the C test binary in --dump mode and decodes the images with
OpenCV, which shares no code with the firmware encoder.
"""
import subprocess
import sys
import tempfile
from pathlib import Path

import cv2

PAYLOADS = [
    ("SH1:ENV:NODE-ENVIRON-1:MZXW6YTBOJUW4ZY3IFBEGRCFI4", 3),
    ("SH1:ENV:NODE-ENV-01:MZXW6YTBOJUW4ZY3IFBEGRCFI4", 3),
    ("SH1:ENV:N1:MZXW6YTBOJUW4ZY3IFBEGRCFI4", 3),
    ("SH1:ENV:N1:AB", 1),
    ("SH1:ENV:N1:AB", 2),
]


def main() -> int:
    if len(sys.argv) != 2:
        print("usage: qr_decode_check.py <path-to-qr_render_tests>", file=sys.stderr)
        return 2
    binary = sys.argv[1]
    detector = cv2.QRCodeDetector()
    failures = []

    with tempfile.TemporaryDirectory() as tmp:
        for index, (text, max_version) in enumerate(PAYLOADS):
            image_path = Path(tmp) / f"qr{index}.pgm"
            subprocess.run(
                [binary, "--dump", text, str(max_version), str(image_path)],
                check=True,
            )
            image = cv2.imread(str(image_path), cv2.IMREAD_GRAYSCALE)
            if image is None:
                failures.append(f"{text!r}: dumped image could not be read")
                continue
            decoded, _, _ = detector.detectAndDecode(image)
            if decoded != text:
                failures.append(f"{text!r}: decoder returned {decoded!r}")
            else:
                print(f"OK  {text}")

    for failure in failures:
        print(f"FAIL {failure}", file=sys.stderr)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
