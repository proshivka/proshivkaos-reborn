#!/bin/sh
# Build the GNU toolchain using the supplied musl-cross-make source, then
# deploy its GCC 14.2 C++ runtime into the custom proshivkaOS musl sysroot.
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
MCM="$ROOT/ports/toolchain/musl-cross-make"
if [ ! -x "$MCM/output/bin/x86_64-linux-musl-g++" ]; then
  sh "$ROOT/ports/toolchain/build.sh"
fi
sh "$ROOT/ports/toolchain/install-runtime.sh"
