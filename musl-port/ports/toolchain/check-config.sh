#!/bin/sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
MCM="$ROOT/ports/toolchain/musl-cross-make"
test -f "$MCM/Makefile"
test -f "$MCM/litecross/Makefile"
test -f "$MCM/hashes/gcc-14.2.0.tar.xz.sha1"
test -d "$MCM/patches/gcc-14.2.0"
grep -q '^TARGET = x86_64-linux-musl$' "$MCM/config.mak"
grep -q '^GCC_VER = 14.2.0$' "$MCM/config.mak"
grep -q '^BINUTILS_VER = 2.33.1$' "$MCM/config.mak"
grep -q '^MUSL_VER = 1.2.5$' "$MCM/config.mak"
echo "musl-cross-make GCC 14.2 configuration: OK"
