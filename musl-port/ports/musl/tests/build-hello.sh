#!/bin/sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
LIB="$ROOT/install-x86_64"
OUT="$ROOT/tests/hello-musl.elf"
[ -f "$LIB/lib/libc.a" ] || { echo "Build musl first: $ROOT/build.sh" >&2; exit 1; }
gcc -nostdlib -static -no-pie -I"$LIB/include" -Wl,-e,_start -Wl,--build-id=none \
  -o "$OUT" "$LIB/lib/crt1.o" "$LIB/lib/crti.o" \
  "$ROOT/tests/hello.c" -L"$LIB/lib" -lc -lgcc \
  "$LIB/lib/crtn.o"
file "$OUT"
readelf -h "$OUT" | grep -E 'Class:|Machine:|Type:'
