#!/bin/sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
MUSL="$ROOT/ports/musl/install-x86_64"
OUT="$ROOT/ports/cxxabi/build"
# Apple's host clang produces Mach-O objects and cannot link ELF, so prefer the
# musl cross compiler built by `make toolchain-build`.
if [ -z "${CXX:-}" ]; then
  for cand in "$ROOT/ports/toolchain/musl-cross-make/output/bin/x86_64-linux-musl-g++" \
              x86_64-linux-musl-g++ g++; do
    if command -v "$cand" >/dev/null 2>&1; then CXX="$cand"; break; fi
  done
fi
if [ -z "${AR:-}" ]; then
  ar_cand="${CXX%-g++}-ar"
  if [ "$ar_cand" != "$CXX" ] && command -v "$ar_cand" >/dev/null 2>&1; then
    AR="$ar_cand"
  else
    AR=ar
  fi
fi
mkdir -p "$OUT"
[ -f "$MUSL/lib/libc.a" ] || sh "$ROOT/ports/musl/build.sh"
# -std=gnu++17: Apple clang still defaults to gnu++98, where `noexcept` is not
# a keyword and the allocation operators fail to parse.
CXXFLAGS="-std=gnu++17 -O2 -ffreestanding -fno-exceptions -fno-rtti -fno-stack-protector -fno-pic -fno-pie -nostdinc++ -I$ROOT/ports/cxxabi/include -I$MUSL/include"
# Keep function-local static guards enabled: they exercise the guard ABI.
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
