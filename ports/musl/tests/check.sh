#!/bin/sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
CC=${CC:-cc}
TMP=${TMPDIR:-/tmp}/pos-musl-backend-$$.o
trap 'rm -f "$TMP"' EXIT
"$CC" -std=c11 -Wall -Wextra -Werror -O2 -ffreestanding -fno-stack-protector -mno-red-zone -I"$ROOT" -c "$ROOT/tests/syscall_backend.c" -o "$TMP"
echo "proshivkaOS musl syscall backend: compile OK"
if [ -f "$ROOT/install-x86_64/include/sys/stat.h" ]; then
  "$CC" -std=c11 -Wall -Wextra -Werror -I"$ROOT/install-x86_64/include" \
    -c "$ROOT/tests/stat-abi.c" -o "$TMP"
  echo "proshivkaOS musl stat/syscall ABI: compile OK"
fi
