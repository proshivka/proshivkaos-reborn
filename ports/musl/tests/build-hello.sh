#!/bin/sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
LIB="$ROOT/install-x86_64"
OUT="$ROOT/tests/hello-musl.elf"
[ -f "$LIB/lib/libc.a" ] || { echo "Build musl first: $ROOT/build.sh" >&2; exit 1; }
# Apple's host gcc/ld are not ELF tools: prefer the musl cross compiler that
# `make toolchain-build` produces, then any x86_64 bare-metal/ELF compiler.
if [ -z "${CC:-}" ]; then
  for cand in "$ROOT/../toolchain/musl-cross-make/output/bin/x86_64-linux-musl-gcc" \
              x86_64-linux-musl-gcc x86_64-elf-gcc x86_64-none-elf-gcc gcc; do
    if command -v "$cand" >/dev/null 2>&1; then CC="$cand"; break; fi
  done
fi
"$CC" -nostdlib -static -no-pie -I"$LIB/include" -Wl,-e,_start -Wl,--build-id=none \
  -o "$OUT" "$LIB/lib/crt1.o" "$LIB/lib/crti.o" \
  "$ROOT/tests/hello.c" -L"$LIB/lib" -lc -lgcc \
  "$LIB/lib/crtn.o"
file "$OUT"
readelf -h "$OUT" | grep -E 'Class:|Machine:|Type:'
