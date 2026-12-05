#!/bin/sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
SYSROOT=${SYSROOT:-$ROOT/ports/musl/install-x86_64}
TARGET=x86_64-linux-musl
TC="$ROOT/ports/toolchain/musl-cross-make/output"
CXX=${CXX:-$TC/bin/$TARGET-g++}
LIB="$SYSROOT/usr/lib/libstdc++.a"
SUPC="$SYSROOT/usr/lib/libsupc++.a"
GCC_EH="$SYSROOT/usr/lib/libgcc_eh.a"
GCC="$SYSROOT/usr/lib/libgcc.a"
INC="$SYSROOT/usr/include/c++/14.2.0"
if [ ! -f "$LIB" ] || [ ! -d "$INC" ]; then
  echo "libstdc++ is not installed; run make libstdcxx-build" >&2; exit 2
fi
[ -x "$CXX" ] || { echo "missing compiler: $CXX" >&2; exit 2; }
OUT="$ROOT/ports/libstdcxx/build-x86_64"
mkdir -p "$OUT"
"$CXX" --sysroot="$SYSROOT" -B"$SYSROOT/lib" -std=gnu++17 -O2 -fno-builtin -fno-pic -fno-pie \
  -static -fexceptions -frtti -nostdinc++ \
  -isystem "$INC" -isystem "$INC/$TARGET" -isystem "$INC/backward" \
  -isystem "$SYSROOT/include" \
  "$ROOT/ports/libstdcxx/tests/smoke.cpp" \
  -Wl,--start-group "$LIB" "$SUPC" "$GCC_EH" "$GCC" \
  "$SYSROOT/lib/libc.a" -Wl,--end-group -o "$OUT/libstdcxx-smoke.elf"
if nm -u "$OUT/libstdcxx-smoke.elf" | grep -q .; then
  nm -u "$OUT/libstdcxx-smoke.elf"
  echo "unresolved symbols in libstdc++ smoke ELF" >&2; exit 1
fi
readelf -h "$OUT/libstdcxx-smoke.elf" | grep -q 'Advanced Micro Devices X86-64'
readelf -l "$OUT/libstdcxx-smoke.elf" >/dev/null
echo "libstdc++ static-link smoke check: OK"
