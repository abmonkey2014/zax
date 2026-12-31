#!/usr/bin/env sh
set -eu

VER="1.0.0"
SRCS="src/arena.c src/lexer.c src/parser.c src/heal.c src/codegen_arm64.c src/codegen_x86_64.c src/elf.c src/main_portable.c"

build_linux() {
  ARCH="$1"
  ZIG_TARGET="$2"
  STAGE="dist/linux_${ARCH}"
  rm -rf "$STAGE"
  mkdir -p "$STAGE/data/usr/local/bin" "$STAGE/data/usr/local/share/zax" "$STAGE/ctrl"

  zig cc -target "$ZIG_TARGET" -O3 -std=c11 -Isrc $SRCS -o "$STAGE/data/usr/local/bin/zaxc"
  chmod 755 "$STAGE/data/usr/local/bin/zaxc"
  cp README.md AI_INSTRUCTIONS.md "$STAGE/data/usr/local/share/zax/"

  # .tar.gz
  cp "$STAGE/data/usr/local/bin/zaxc" "$STAGE/zaxc"
  tar -czf "dist/zax-${VER}-linux-${ARCH}.tar.gz" -C "$STAGE" zaxc -C ../.. README.md AI_INSTRUCTIONS.md scripts/install.sh
  rm -f "$STAGE/zaxc"

  # .deb (standard ar archive: debian-binary + control.tar.gz + data.tar.gz)
  printf "2.0\n" > "$STAGE/debian-binary"
  cat > "$STAGE/ctrl/control" <<EOF
Package: zax
Version: ${VER}
Section: devel
Priority: optional
Architecture: ${ARCH}
Maintainer: ZAX Project
Description: AI-native self-healing programming language and direct machine-code compiler
EOF
  tar -czf "$STAGE/control.tar.gz" -C "$STAGE/ctrl" control
  tar -czf "$STAGE/data.tar.gz" -C "$STAGE/data" usr
  rm -f "dist/zax-${VER}-linux-${ARCH}.deb"
  ar rc "dist/zax-${VER}-linux-${ARCH}.deb" "$STAGE/debian-binary" "$STAGE/control.tar.gz" "$STAGE/data.tar.gz"
}

build_linux amd64 x86_64-linux-musl
build_linux i386  x86-linux-musl
build_linux arm64 aarch64-linux-musl
build_linux armhf arm-linux-musleabihf

ls -lh dist/*.deb dist/*linux*.tar.gz
