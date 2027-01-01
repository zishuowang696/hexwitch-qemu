#!/usr/bin/env python3
"""QTest coverage for the MT7981 sysbus-xHCI host and IPPC block."""

import argparse
import os
import tempfile

from test_mt7981_flash import QTest

XHCI_BASE = 0x11200000
IPPC_BASE = 0x11203e00


def test_xhci_registers(qemu, bootrom, log_dir):
    log = os.path.join(log_dir, "xhci.log")
    q = QTest(qemu, bootrom, [], log)
    try:
        cap = q.readl(XHCI_BASE + 0x00)
        assert cap & 0xff == 0x40, hex(cap)          # CAPLENGTH
        assert (cap >> 16) == 0x100, hex(cap)        # xHCI v1.0

        hcs1 = q.readl(XHCI_BASE + 0x04)
        assert (hcs1 & 0xff) == 32, hex(hcs1)        # 32 device slots
        assert ((hcs1 >> 8) & 0x7ff) == 1, hex(hcs1) # 1 interrupter
        assert ((hcs1 >> 24) & 0xff) == 1, hex(hcs1) # 1 USB2 root port

        assert q.readl(XHCI_BASE + 0x10) != 0        # HCCPARAMS1
        assert q.readl(XHCI_BASE + 0x14) == 0x2000   # DBOFF
        assert q.readl(XHCI_BASE + 0x18) == 0x1000   # RTSOFF
        assert q.readl(XHCI_BASE + 0x40) == 0        # USBCMD
        assert q.readl(XHCI_BASE + 0x44) & 1         # USBSTS.HCH halted

        assert q.readl(IPPC_BASE + 0x10) == 0x1d01   # IPPC clocks/resets OK
        assert q.readl(IPPC_BASE + 0x00) == 0
        q.writel(IPPC_BASE + 0x20, 0x12345678)
        assert q.readl(IPPC_BASE + 0x20) == 0x12345678
        print("PASS test_xhci_registers")
    finally:
        q.close()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("qemu", nargs="?", default="./build/qemu-system-aarch64")
    ap.add_argument("--bootrom", default="openwrt-one/out/bootrom.bin")
    args = ap.parse_args()
    if not os.path.exists(args.bootrom):
        raise SystemExit(f"missing bootrom: {args.bootrom} (run build-boot-files.sh first)")

    with tempfile.TemporaryDirectory(prefix="mt7981-xhci-tests-") as tmp:
        test_xhci_registers(args.qemu, args.bootrom, tmp)
    print("All MT7981 xHCI tests passed")


if __name__ == "__main__":
    main()
