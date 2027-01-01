#!/bin/sh
set -eu
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/../.." && pwd)
TMP=$(mktemp)
trap 'rm -f "$TMP"' EXIT
dtc -I dts -O dtb -o "$TMP" "$ROOT/raspi5/dts/raspi5-qemu.dts"
python3 - "$TMP" "$ROOT/hw/arm/raspi5-dtb.inc" <<'PY'
import sys
from pathlib import Path

data = Path(sys.argv[1]).read_bytes()
lines = []
for i in range(0, len(data), 12):
    lines.append("    " + ", ".join(f"0x{b:02x}" for b in data[i:i + 12]) + ",")
out = (
    "/* Generated from raspi5/dts/raspi5-qemu.dts. */\n"
    "#include \"qemu/osdep.h\"\n\n"
    "static const unsigned char raspi5_qemu_dtb_data[] = {\n"
    + "\n".join(lines)
    + "\n};\n"
)
Path(sys.argv[2]).write_text(out)
PY
