#!/bin/sh
set -eu
if [ "$#" -ne 2 ]; then
    echo "usage: $0 <image[.gz|.xz]|image> <out.img>" >&2
    exit 1
fi
IN="$1"
OUT="$2"
case "$IN" in
    *.gz) gzip -dc "$IN" > "$OUT" ;;
    *.xz) xz -dc "$IN" > "$OUT" ;;
    *) cp "$IN" "$OUT" ;;
esac
python3 - "$OUT" <<'PY'
import os
import sys

path = sys.argv[1]
size = os.path.getsize(path)
target = 128 * 1024 * 1024
while target < size:
    target *= 2
os.truncate(path, target)
print(f"{path}: {size} -> {target} bytes")
PY
