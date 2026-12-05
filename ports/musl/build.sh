#!/bin/sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
SRC="$ROOT/upstream"
BUILD="${BUILD_DIR:-$ROOT/build-x86_64}"
PREFIX="${PREFIX:-$ROOT/install-x86_64}"
if [ -z "${CC:-}" ]; then
  if [ -x "$ROOT/../toolchain/musl-cross-make/output/bin/x86_64-linux-musl-gcc" ]; then
    CC="$ROOT/../toolchain/musl-cross-make/output/bin/x86_64-linux-musl-gcc"
  elif command -v x86_64-linux-musl-gcc >/dev/null 2>&1; then
    CC="x86_64-linux-musl-gcc"
  elif command -v x86_64-elf-gcc >/dev/null 2>&1; then
    CC="x86_64-elf-gcc"
  elif command -v x86_64-none-elf-gcc >/dev/null 2>&1; then
    CC="x86_64-none-elf-gcc"
  elif command -v x86_64-linux-gnu-gcc >/dev/null 2>&1; then
    CC="x86_64-linux-gnu-gcc"
  else
    CC="gcc"
  fi
fi
if [ -z "${AR:-}" ]; then
  cand="${CC%-gcc}-ar"
  if [ "$cand" != "$CC" ] && command -v "$cand" >/dev/null 2>&1; then
    AR="$cand"
  elif command -v x86_64-linux-musl-ar >/dev/null 2>&1; then
    AR="x86_64-linux-musl-ar"
  elif command -v x86_64-elf-ar >/dev/null 2>&1; then
    AR="x86_64-elf-ar"
  elif command -v llvm-ar >/dev/null 2>&1; then
    AR="llvm-ar"
  else
    AR="ar"
  fi
fi
if [ -z "${RANLIB:-}" ]; then
  cand="${CC%-gcc}-ranlib"
  if [ "$cand" != "$CC" ] && command -v "$cand" >/dev/null 2>&1; then
    RANLIB="$cand"
  elif command -v x86_64-linux-musl-ranlib >/dev/null 2>&1; then
    RANLIB="x86_64-linux-musl-ranlib"
  elif command -v x86_64-elf-ranlib >/dev/null 2>&1; then
    RANLIB="x86_64-elf-ranlib"
  elif command -v llvm-ranlib >/dev/null 2>&1; then
    RANLIB="llvm-ranlib"
  else
    RANLIB="ranlib"
  fi
fi
if [ ! -f "$SRC/configure" ]; then
  echo "musl source missing: $SRC" >&2; exit 1
fi
# Keep the vendored upstream x86_64 compiler ABI, but install our kernel syscall
# table into the exact include path consumed by musl's configure/make rules.
cp "$ROOT/arch/proshivkaos/bits/syscall.h.in" "$SRC/arch/x86_64/bits/syscall.h.in"
mkdir -p "$BUILD"
# config.mak stores an absolute source path and compiler. Reconfigure if this
# tree was unpacked/moved or if a different compiler is selected.
if [ -f "$BUILD/config.mak" ] && { ! grep -Fq "$SRC" "$BUILD/config.mak" || ! grep -Fq "CC = $CC" "$BUILD/config.mak"; }; then
  rm -rf "$BUILD"
  mkdir -p "$BUILD"
fi
cd "$BUILD"
# musl generates obj/include/bits/syscall.h from the upstream arch file.
# Invalidate only that generated header when the port table changes.
rm -f obj/include/bits/syscall.h
if [ ! -f config.mak ]; then
  sh "$SRC/configure" --target=x86_64-linux-musl --prefix="$PREFIX" \
    CC="$CC" CFLAGS="-O2 -pipe" --disable-shared --enable-static \
    --disable-wrapper
fi
# Ensure ELF-capable archiver/ranlib and shell-invoked install script are used.
sed "/^INSTALL = /d; s|^AR = .*|AR = $AR|; s|^RANLIB = .*|RANLIB = $RANLIB|" config.mak > config.mak.tmp
printf 'INSTALL = sh $(srcdir)/tools/install.sh\n' >> config.mak.tmp
mv config.mak.tmp config.mak
make -j"${JOBS:-2}"
make install
printf '\nBuilt static musl for proshivkaOS at %s\n' "$PREFIX"
