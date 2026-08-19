#!/usr/bin/env bash
# Compare one downloaded file against its digest in models/checksums.sha256.
# On mismatch the file is deleted so a tampered weight can never be loaded.
#
# Usage: verify_pinned_file.sh <path-relative-to-repo-root> [manifest-key]
#
# The optional manifest key lets a staging file (foo.onnx.tmp) be checked
# against the digest pinned for its final name, so a bad download is caught
# before it is ever moved into place.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
MANIFEST="$ROOT/models/checksums.sha256"
RELATIVE="${1:?usage: verify_pinned_file.sh <path-relative-to-repo-root> [manifest-key]}"
KEY="${2:-$RELATIVE}"
TARGET="$ROOT/$RELATIVE"

[[ -f "$MANIFEST" ]] || { echo "checksum manifest missing: $MANIFEST" >&2; exit 1; }
# rm -f on a symlink unlinks the link and leaves the payload in place, so refuse
# to treat a symlinked weight as verifiable at all.
if [[ -L "$TARGET" ]]; then
  echo "refusing to verify a symlink: $TARGET" >&2
  exit 1
fi
[[ -f "$TARGET" ]] || { echo "file to verify does not exist: $TARGET" >&2; exit 1; }

EXPECTED="$(awk -v want="$KEY" '$1 !~ /^#/ && $2 == want { print $1 }' "$MANIFEST")"
if [[ -z "$EXPECTED" ]]; then
  echo "no pinned digest for $KEY in $MANIFEST" >&2
  echo "add one before using this file in production" >&2
  rm -f "$TARGET"
  exit 1
fi

ACTUAL="$(sha256sum "$TARGET" | cut -d' ' -f1)"
if [[ "$ACTUAL" != "$EXPECTED" ]]; then
  echo "CHECKSUM MISMATCH for $KEY" >&2
  echo "  expected $EXPECTED" >&2
  echo "  actual   $ACTUAL" >&2
  rm -f "$TARGET"
  echo "  removed  $TARGET" >&2
  exit 1
fi

echo "verified $KEY ($ACTUAL)"
