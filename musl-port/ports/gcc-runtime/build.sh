#!/bin/sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
VENDOR="$ROOT/ports/gcc-runtime/vendor/x86_64"
OUT="$ROOT/ports/gcc-runtime/build"
MUSL="$ROOT/ports/musl/install-x86_64"
CC=${CC:-gcc}
AR=${AR:-ar}
mkdir -p "$OUT"
[ -f "$MUSL/lib/libc.a" ] || "$ROOT/ports/musl/build.sh"
for a in libsupc++.a libgcc_eh.a libgcc.a; do
  if [ -f "$VENDOR/$a" ]; then
    cp "$VENDOR/$a" "$OUT/$a"
  else
    src=$($CC -print-file-name="$a")
    [ -f "$src" ] || { echo "missing GCC runtime archive: $a" >&2; exit 1; }
    cp "$src" "$OUT/$a"
  fi
done
$CC -O2 -ffreestanding -fno-stack-protector -fno-pic -fno-pie \
  -c "$ROOT/ports/gcc-runtime/src/compat.c" -o "$OUT/compat.o"
$AR rcs "$OUT/libproshivkaos_gcc_compat.a" "$OUT/compat.o"
