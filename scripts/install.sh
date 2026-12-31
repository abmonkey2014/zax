#!/usr/bin/env sh
set -eu

PREFIX="${PREFIX:-/usr/local}"
BIN_DIR="$PREFIX/bin"
SHARE_DIR="$PREFIX/share/zax"

mkdir -p "$BIN_DIR" "$SHARE_DIR"
cp zaxc "$BIN_DIR/zaxc"
chmod 755 "$BIN_DIR/zaxc"
[ -f README.md ] && cp README.md "$SHARE_DIR/README.md"
[ -f AI_INSTRUCTIONS.md ] && cp AI_INSTRUCTIONS.md "$SHARE_DIR/AI_INSTRUCTIONS.md"

echo "Installed zaxc to $BIN_DIR/zaxc"
