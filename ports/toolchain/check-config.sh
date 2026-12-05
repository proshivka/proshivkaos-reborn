#!/bin/sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
MCM="$ROOT/ports/toolchain/musl-cross-make"
test -f "$MCM/Makefile"
test -f "$MCM/litecross/Makefile"
test -f "$MCM/hashes/gcc-14.2.0.tar.xz.sha1"
test -d "$MCM/patches/gcc-14.2.0"
# config.mak is ignored inside the vendored checkout, so the project keeps
# the authoritative copy next to build.sh.
CFG="$ROOT/ports/toolchain/config.mak"
test -f "$CFG"
grep -q '^TARGET = x86_64-linux-musl$' "$CFG"
grep -q '^GCC_VER = 14.2.0$' "$CFG"
grep -q '^BINUTILS_VER = 2.33.1$' "$CFG"
grep -q '^MUSL_VER = 1.2.5$' "$CFG"
echo "musl-cross-make GCC 14.2 configuration: OK"
