#!/usr/bin/env python3
"""Guard the QR encoder's stack frame against the tasks that have to call it.

The encoder runs from the display/UI task, whose FreeRTOS stacks are 4096 and
6144 bytes. Sizing its scratch buffers for QR version 40 gave it an 8560-byte
frame, which would have overflowed both. This compiles the translation unit
with -fstack-usage and fails if any function's frame exceeds the budget.
"""
import re
import subprocess
import sys
import tempfile
from pathlib import Path

BUDGET_BYTES = 2048


def main() -> int:
    if len(sys.argv) != 4:
        print("usage: stack_budget_check.py <cc> <source.c> <include-dir>", file=sys.stderr)
        return 2
    cc, source, include_dir = sys.argv[1:4]

    with tempfile.TemporaryDirectory() as tmp:
        subprocess.run(
            [cc, "-c", "-O2", "-fstack-usage", "-I", include_dir,
             "-o", str(Path(tmp) / "qrcodegen.o"), source],
            cwd=tmp, check=True,
        )
        reports = list(Path(tmp).glob("*.su"))
        if not reports:
            print("no -fstack-usage report produced", file=sys.stderr)
            return 1
        over = []
        for line in reports[0].read_text().splitlines():
            fields = line.split("\t")
            if len(fields) < 2:
                continue
            name = fields[0].rsplit(":", 1)[-1]
            frame = int(fields[1])
            if frame > BUDGET_BYTES:
                over.append((name, frame))

    for name, frame in sorted(over, key=lambda item: -item[1]):
        print(f"FAIL {name}: {frame} bytes of stack, budget is {BUDGET_BYTES}",
              file=sys.stderr)
    if over:
        return 1
    print(f"all frames within {BUDGET_BYTES} bytes")
    return 0


if __name__ == "__main__":
    sys.exit(main())
