#!/bin/sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
MUSL="$ROOT/ports/musl/install-x86_64"
OUT="$ROOT/ports/cxxabi/build"
CXX="${CXX:-g++}"
AR="${AR:-ar}"
mkdir -p "$OUT"
[ -f "$MUSL/lib/libc.a" ] || "$ROOT/ports/musl/build.sh"
CXXFLAGS="-O2 -ffreestanding -fno-exceptions -fno-rtti -fno-threadsafe-statics -fno-use-cxa-atexit -fno-stack-protector -fno-pic -fno-pie -nostdinc++ -I$ROOT/ports/cxxabi/include -I$MUSL/include"
# Keep function-local static guards enabled: they exercise the guard ABI.
CXXFLAGS="-O2 -ffreestanding -fno-exceptions -fno-rtti -fno-stack-protector -fno-pic -fno-pie -nostdinc++ -I$ROOT/ports/cxxabi/include -I$MUSL/include"
$CXX $CXXFLAGS -c "$ROOT/ports/cxxabi/src/runtime.cpp" -o "$OUT/runtime.o"
$CXX $CXXFLAGS -c "$ROOT/ports/cxxabi/src/nothrow.cpp" -o "$OUT/nothrow.o"
$AR rcs "$OUT/libproshivkaos_cxxabi.a" "$OUT/runtime.o" "$OUT/nothrow.o"
$CXX $CXXFLAGS -c "$ROOT/ports/cxxabi/tests/smoke.cpp" -o "$OUT/smoke.o"
$CXX -nostdlib -static -no-pie -Wl,-e,_start -Wl,--build-id=none \
  -o "$OUT/cxxabi-smoke.elf" "$MUSL/lib/crt1.o" "$MUSL/lib/crti.o" \
  "$OUT/smoke.o" "$OUT/libproshivkaos_cxxabi.a" -L"$MUSL/lib" -lc -lgcc \
  "$MUSL/lib/crtn.o"
file "$OUT/cxxabi-smoke.elf"
readelf -h "$OUT/cxxabi-smoke.elf" | grep -E 'Class:|Machine:|Type:'
