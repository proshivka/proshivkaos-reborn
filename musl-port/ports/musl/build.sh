#!/bin/sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
SRC="$ROOT/upstream"
BUILD="${BUILD_DIR:-$ROOT/build-x86_64}"
PREFIX="${PREFIX:-$ROOT/install-x86_64}"
CC="${CC:-gcc}"
if [ ! -f "$SRC/configure" ]; then
  echo "musl source missing: $SRC" >&2; exit 1
fi
# Keep the vendored upstream x86_64 compiler ABI, but install our kernel syscall
# table into the exact include path consumed by musl's configure/make rules.
cp "$ROOT/arch/proshivkaos/bits/syscall.h.in" "$SRC/arch/x86_64/bits/syscall.h.in"
mkdir -p "$BUILD"
# config.mak stores an absolute source path. Reconfigure if this tree was
# unpacked or moved since the previous build.
if [ -f "$BUILD/config.mak" ] && ! grep -Fq "$SRC" "$BUILD/config.mak"; then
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
# Host tools are used for this bring-up build; only generated objects target x86_64.
sed 's|^AR = .*|AR = ar|; s|^RANLIB = .*|RANLIB = ranlib|' config.mak > config.mak.tmp
mv config.mak.tmp config.mak
make -j"${JOBS:-2}"
make install
printf '\nBuilt static musl for proshivkaOS at %s\n' "$PREFIX"
