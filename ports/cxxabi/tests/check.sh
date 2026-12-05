#!/bin/sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../../.." && pwd)
sh "$ROOT/ports/cxxabi/build.sh"
ELF="$ROOT/ports/cxxabi/build/cxxabi-smoke.elf"
# Apple's nm rejects ELF files; prefer a binutils that understands them.
if [ -z "${NM:-}" ]; then
  for cand in "$ROOT/ports/toolchain/musl-cross-make/output/bin/x86_64-linux-musl-nm" \
              x86_64-elf-nm x86_64-linux-musl-nm nm; do
    if command -v "$cand" >/dev/null 2>&1; then NM="$cand"; break; fi
  done
fi
for sym in __cxa_guard_acquire __cxa_guard_release __cxa_guard_abort __cxa_pure_virtual __cxa_atexit; do
  "$NM" "$ELF" | grep -q " $sym$" || { echo "missing C++ ABI symbol: $sym" >&2; exit 1; }
done
if "$NM" -u "$ELF" | grep -q .; then
  echo "unexpected undefined symbols in C++ smoke ELF" >&2
  "$NM" -u "$ELF"
  exit 1
fi
echo "C++ ABI static-link checks: OK"
