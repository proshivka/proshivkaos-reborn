#!/bin/sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../../.." && pwd)
"$ROOT/ports/cxxabi/build.sh"
ELF="$ROOT/ports/cxxabi/build/cxxabi-smoke.elf"
NM=${NM:-nm}
for sym in __cxa_guard_acquire __cxa_guard_release __cxa_guard_abort __cxa_pure_virtual __cxa_atexit; do
  "$NM" "$ELF" | grep -q " $sym$" || { echo "missing C++ ABI symbol: $sym" >&2; exit 1; }
done
if "$NM" -u "$ELF" | grep -q .; then
  echo "unexpected undefined symbols in C++ smoke ELF" >&2
  "$NM" -u "$ELF"
  exit 1
fi
echo "C++ ABI static-link checks: OK"
