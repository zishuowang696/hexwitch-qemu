#!/bin/sh
set -eu
ROOT="$1"
OUT="$2"
HERE=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
CC="${CROSS_CC:-aarch64-linux-gnu-gcc}"
"$CC" -static -O2 -o "$ROOT/init" "$HERE/rootfs/init-uartsh.c"
chmod +x "$ROOT/init"
(cd "$ROOT" && find . -print0 | cpio --null -ov --format=newc 2>/dev/null | gzip -9) > "$OUT"
echo "wrote $OUT"
