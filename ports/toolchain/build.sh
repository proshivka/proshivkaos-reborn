#!/bin/sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
MCM="$ROOT/ports/toolchain/musl-cross-make"
JOBS=${JOBS:-$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 2)}
if ! command -v make >/dev/null 2>&1; then
  echo "make is required" >&2; exit 2
fi
for tool in gcc g++ make tar xz wget sha1sum; do
  command -v "$tool" >/dev/null 2>&1 || {
    echo "missing host build tool: $tool" >&2; exit 2;
  }
done
echo "[toolchain] GCC 14.2.0 / binutils 2.33.1 / generic musl 1.2.5"
echo "[toolchain] GCC source is fetched by musl-cross-make and SHA1-verified;"
echo "[toolchain] no GCC source archive upload is required."
# musl-cross-make/.gitignore excludes config.mak, so the tracked copy lives
# in ports/toolchain/ and is installed here before every build.
cp "$ROOT/ports/toolchain/config.mak" "$MCM/config.mak"
make -C "$MCM" -j"$JOBS"
make -C "$MCM" -j"$JOBS" install
TC="$MCM/output"
CXX="$TC/bin/x86_64-linux-musl-g++"
CC="$TC/bin/x86_64-linux-musl-gcc"
[ -x "$CC" ] && [ -x "$CXX" ] || {
  echo "musl-cross-make did not produce the expected compiler" >&2; exit 1;
}
"$CC" --version | head -n 1
"$CXX" --version | head -n 1
printf '%s\n' "$TC" > "$ROOT/ports/toolchain/toolchain.path"
echo "Toolchain installed: $TC"
