#!/bin/sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
VENDOR="$ROOT/ports/gcc-runtime/vendor/x86_64"
OUT="$ROOT/ports/gcc-runtime/build"
MUSL="$ROOT/ports/musl/install-x86_64"
# compat.c must be an ELF object; Apple's host gcc produces Mach-O. Prefer the
# musl cross compiler from `make toolchain-build`.
if [ -z "${CC:-}" ]; then
  for cand in "$ROOT/ports/toolchain/musl-cross-make/output/bin/x86_64-linux-musl-gcc" \
              x86_64-linux-musl-gcc x86_64-elf-gcc gcc; do
    if command -v "$cand" >/dev/null 2>&1; then CC="$cand"; break; fi
  done
fi
if [ -z "${AR:-}" ]; then
  ar_cand="${CC%-gcc}-ar"
  if [ "$ar_cand" != "$CC" ] && command -v "$ar_cand" >/dev/null 2>&1; then
    AR="$ar_cand"
  else
    AR=ar
  fi
fi
mkdir -p "$OUT"
[ -f "$MUSL/lib/libc.a" ] || sh "$ROOT/ports/musl/build.sh"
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
