#!/bin/sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../../.." && pwd)
sh "$ROOT/ports/gcc-runtime/build.sh"
sh "$ROOT/ports/cxxabi/build.sh"
OUT="$ROOT/ports/gcc-runtime/build"
MUSL="$ROOT/ports/musl/install-x86_64/lib"
# ELF objects and linking need the musl cross toolchain; Apple's clang/ld
# cannot produce or link x86_64 ELF images.
if [ -z "${CXX:-}" ]; then
  for cand in "$ROOT/ports/toolchain/musl-cross-make/output/bin/x86_64-linux-musl-g++" \
              x86_64-linux-musl-g++ g++; do
    if command -v "$cand" >/dev/null 2>&1; then CXX="$cand"; break; fi
  done
fi
if [ -z "${NM:-}" ]; then
  for cand in "$ROOT/ports/toolchain/musl-cross-make/output/bin/x86_64-linux-musl-nm" \
              x86_64-elf-nm x86_64-linux-musl-nm nm; do
    if command -v "$cand" >/dev/null 2>&1; then NM="$cand"; break; fi
  done
fi
$CXX -std=gnu++17 -O2 -ffreestanding -fexceptions -frtti -fno-stack-protector \
  -fno-pic -fno-pie -nostdinc++ -c \
  "$ROOT/ports/gcc-runtime/tests/exceptions.cpp" -o "$OUT/exceptions.o"
$CXX -nostdlib -static -no-pie -Wl,-e,_start -Wl,--eh-frame-hdr \
  -Wl,--build-id=none -Wl,--start-group \
  "$MUSL/crt1.o" "$MUSL/crti.o" "$OUT/exceptions.o" \
  "$ROOT/ports/cxxabi/build/libproshivkaos_cxxabi.a" \
  "$OUT/libproshivkaos_gcc_compat.a" "$OUT/libsupc++.a" \
  "$OUT/libgcc_eh.a" "$MUSL/libc.a" "$OUT/libgcc.a" \
  -Wl,--end-group "$MUSL/crtn.o" -o "$OUT/cxx-exceptions.elf"
for sym in __cxa_throw __cxa_begin_catch __gxx_personality_v0 _Unwind_RaiseException __dynamic_cast; do
  "$NM" "$OUT/cxx-exceptions.elf" | grep -q " $sym$" || {
    echo "missing C++ runtime symbol: $sym" >&2; exit 1;
  }
done
if "$NM" -u "$OUT/cxx-exceptions.elf" | grep -q .; then
  echo "unexpected undefined symbols in C++ exception ELF" >&2
  "$NM" -u "$OUT/cxx-exceptions.elf"
  exit 1
fi
readelf -h "$OUT/cxx-exceptions.elf" | grep -q 'Advanced Micro Devices X86-64'
echo "GCC C++ runtime static-link checks: OK"
