#!/usr/bin/env python3
"""QTest coverage for MT7981 SPI-NAND persistence and SPI-NOR writes."""

import argparse
import base64
import os
import socket
import struct
import subprocess
import sys
import tempfile
import time
import zlib

RAM_BASE = 0x40000000
TX_ADDR = RAM_BASE + 0x1000
RX_ADDR = RAM_BASE + 0x4000

SPIM2_BASE = 0x11009000   # SPI-NOR
SPIM_BASE = 0x1100a000    # SPI-NAND
NFI_BASE = 0x11005000
SNF_BASE = NFI_BASE + 0x500
NFI_CNFG = 0x000
NFI_CON = 0x008
NFI_STRDATA = 0x040
NFI_STRADDR = 0x080
SNF_MAC_CTL = 0x000
SNF_MAC_OUTL = 0x004
SNF_GPRAM = 0x300
SPIM_CFG0 = 0x00
SPIM_CFG1 = 0x04
SPIM_TX_SRC = 0x08
SPIM_RX_DST = 0x0c
SPIM_CMD = 0x18
SPIM_STATUS1 = 0x20
SPIM_CFG3 = 0x40
SPIM_CMD_ACT = 0x1
SPIM_CMD_RST = 0x4
SPIM_CMD_RX_DMA = 0x400
SPIM_CMD_TX_DMA = 0x800

NAND_PAGE = 2048
NAND_OOB = 64
NAND_STRIDE = NAND_PAGE + NAND_OOB


class QTest:
    def __init__(self, qemu, bootrom, extra_args, log_path):
        self.tmp = tempfile.TemporaryDirectory(prefix="mt7981-qtest-")
        sock_path = os.path.join(self.tmp.name, "qtest.sock")
        srv = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        srv.bind(sock_path)
        srv.listen(1)
        args = [
            qemu,
            "-M", "openwrt-one",
            "-accel", "qtest",
            "-display", "none",
            "-serial", "none",
            "-monitor", "none",
            "-bios", bootrom,
            "-qtest", "unix:" + sock_path,
        ] + extra_args
        self.log = open(log_path, "wb")
        self.proc = subprocess.Popen(args, stdout=subprocess.DEVNULL,
                                     stderr=self.log)
        srv.settimeout(10)
        self.conn, _ = srv.accept()
        self.conn.settimeout(10)
        self.f = self.conn.makefile("rwb", buffering=0)
        srv.close()

    def close(self):
        if self.proc.poll() is None:
            self.proc.terminate()
            try:
                self.proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                self.proc.kill()
                self.proc.wait(timeout=5)
        self.f.close()
        self.conn.close()
        self.log.close()
        self.tmp.cleanup()

    def _cmd(self, text):
        self.f.write((text + "\n").encode())
        line = self.f.readline().decode().strip()
        if not line.startswith("OK"):
            raise RuntimeError(f"qtest command failed: {text!r}: {line!r}")
        return line[3:].strip()

    def writeq(self, addr, val):
        self._cmd(f"writeq 0x{addr:x} 0x{val:x}")

    def readq(self, addr):
        return int(self._cmd(f"readq 0x{addr:x}"), 0)

    def writeb(self, addr, val):
        self._cmd(f"writeb 0x{addr:x} 0x{val:x}")

    def readb(self, addr):
        return int(self._cmd(f"readb 0x{addr:x}"), 0)

    def writel(self, addr, val):
        self._cmd(f"writel 0x{addr:x} 0x{val:x}")

    def readl(self, addr):
        return int(self._cmd(f"readl 0x{addr:x}"), 0)

    def memwrite(self, addr, data):
        enc = base64.b64encode(data).decode()
        self._cmd(f"b64write 0x{addr:x} 0x{len(data):x} {enc}")

    def memread(self, addr, size):
        enc = self._cmd(f"b64read 0x{addr:x} 0x{size:x}")
        return base64.b64decode(enc)

    def clock_step(self, ns=2000):
        self._cmd(f"clock_step {ns}")


def spim_xfer(q, base, tx, cmd_len, addr_len, rx_len=0, data_len=None):
    if data_len is None:
        data_len = len(tx) - cmd_len - addr_len
    nodata = data_len == 0 and rx_len == 0
    if rx_len:
        data_len = rx_len
    q.memwrite(TX_ADDR, tx)
    if rx_len:
        q.memwrite(RX_ADDR, b"\x00" * rx_len)
    if nodata:
        cfg1 = 0
    else:
        if data_len < 1 or data_len > 0x10000:
            raise ValueError(f"unsupported SPIM data_len {data_len}")
        cfg1 = ((data_len - 1) << 16)
    cfg3 = (cmd_len << 8) | (addr_len << 12) | (1 << 5 if nodata else 0)
    q.writeq(base + SPIM_CFG1, cfg1)
    q.writeq(base + SPIM_CFG3, cfg3)
    q.writeq(base + SPIM_TX_SRC, TX_ADDR)
    if rx_len:
        q.writeq(base + SPIM_RX_DST, RX_ADDR)
    cmd = SPIM_CMD_ACT | SPIM_CMD_TX_DMA
    if rx_len:
        cmd |= SPIM_CMD_RX_DMA
    q.writeq(base + SPIM_CMD, cmd)
    q.clock_step()
    if (q.readq(base + SPIM_STATUS1) & 0xffffffff) != 1:
        raise AssertionError("SPIM transfer did not complete")
    if rx_len:
        return q.memread(RX_ADDR, rx_len)
    return b""


def nor_read(q, addr, size):
    tx = b"\x03" + addr.to_bytes(3, "big")
    return spim_xfer(q, SPIM2_BASE, tx, 1, 3, rx_len=size)


def nor_read_status(q):
    return spim_xfer(q, SPIM2_BASE, b"\x05", 1, 0, rx_len=1)[0]


def nor_wren(q):
    spim_xfer(q, SPIM2_BASE, b"\x06", 1, 0)


def nor_pp(q, addr, data):
    tx = b"\x02" + addr.to_bytes(3, "big") + data
    spim_xfer(q, SPIM2_BASE, tx, 1, 3, data_len=len(data))


def nor_erase(q, cmd, addr):
    tx = bytes([cmd]) + addr.to_bytes(3, "big")
    spim_xfer(q, SPIM2_BASE, tx, 1, 3)


def nand_prog_load(q, col, data):
    tx = b"\x02" + col.to_bytes(2, "big") + data
    spim_xfer(q, SPIM_BASE, tx, 1, 2, data_len=len(data))


def nand_prog_exec(q, page):
    tx = b"\x10" + page.to_bytes(3, "big")
    spim_xfer(q, SPIM_BASE, tx, 1, 3)


def nand_load_page(q, page):
    tx = b"\x13" + page.to_bytes(3, "big")
    spim_xfer(q, SPIM_BASE, tx, 1, 3)


def nand_read_cache(q, col, size):
    tx = b"\x03" + col.to_bytes(2, "big")
    return spim_xfer(q, SPIM_BASE, tx, 1, 2, rx_len=size)


def nand_erase_block(q, page):
    tx = b"\xd8" + page.to_bytes(3, "big")
    spim_xfer(q, SPIM_BASE, tx, 1, 3)


def test_spi_nor_write_erase(qemu, bootrom, log_dir):
    log = os.path.join(log_dir, "nor.log")
    q = QTest(qemu, bootrom, [], log)
    try:
        assert spim_xfer(q, SPIM2_BASE, b"\x9f", 1, 0, rx_len=3) == b"\xef\x40\x18"
        base = 0x8000
        assert nor_read(q, base, 16) == b"\xff" * 16

        nor_wren(q)
        assert nor_read_status(q) & 0x02
        payload = b"MT7981 SPI-NOR write/erase test"
        nor_pp(q, base, payload)
        assert not (nor_read_status(q) & 0x02)
        assert nor_read(q, base, len(payload)) == payload
        assert nor_read(q, base + len(payload), 4) == b"\xff" * 4

        nor_wren(q)
        nor_erase(q, 0x20, base)
        assert nor_read(q, base, len(payload)) == b"\xff" * len(payload)
        assert nor_read_status(q) & 0x02 == 0

        block = base + 0x2000
        nor_wren(q)
        nor_pp(q, block, b"\x12" * 64)
        assert nor_read(q, block, 64) == b"\x12" * 64
        nor_wren(q)
        nor_erase(q, 0xd8, block)
        assert nor_read(q, block, 64) == b"\xff" * 64
        print("PASS test_spi_nor_write_erase")
    finally:
        q.close()


def make_packed_nand(path, pages=128):
    blank = b"\xff" * NAND_PAGE
    oob = bytearray(b"\xff" * NAND_OOB)
    oob[8:12] = struct.pack("<I", zlib.crc32(blank) & 0xffffffff)
    with open(path, "wb") as f:
        for _ in range(pages):
            f.write(blank + bytes(oob))


def make_data_only_nand(path, pages=8):
    with open(path, "wb") as f:
        f.write(b"\xff" * (pages * NAND_PAGE))


def test_nand_persistence(qemu, bootrom, log_dir):
    image = os.path.join(log_dir, "nand-persist.img")
    make_packed_nand(image)

    page = 1
    data = bytes((i * 7 + 3) & 0xff for i in range(NAND_PAGE))
    oob = bytearray(b"\xff" * NAND_OOB)
    oob[8:12] = struct.pack("<I", zlib.crc32(data) & 0xffffffff)
    expected = data + bytes(oob)

    q = QTest(qemu, bootrom,
              ["-drive", f"if=none,id=nand,format=raw,file={image}"],
              os.path.join(log_dir, "nand1.log"))
    try:
        nand_prog_load(q, 0, data)
        # load OOB as well
        nand_prog_load(q, NAND_PAGE, bytes(oob))
        nand_prog_exec(q, page)
        nand_load_page(q, page)
        assert nand_read_cache(q, 0, NAND_PAGE) == data
        assert nand_read_cache(q, NAND_PAGE, NAND_OOB) == bytes(oob)

        # erase a different block (block 8 = page 512) and ensure persistence
        nand_erase_block(q, 512)
    finally:
        q.close()

    with open(image, "rb") as f:
        f.seek(page * NAND_STRIDE)
        assert f.read(NAND_STRIDE) == expected

    q = QTest(qemu, bootrom,
              ["-drive", f"if=none,id=nand,format=raw,file={image}"],
              os.path.join(log_dir, "nand2.log"))
    try:
        nand_load_page(q, page)
        assert nand_read_cache(q, 0, NAND_PAGE) == data
        assert nand_read_cache(q, NAND_PAGE, NAND_OOB) == bytes(oob)
        nand_erase_block(q, page)
        nand_load_page(q, page)
        assert nand_read_cache(q, 0, NAND_PAGE) == b"\xff" * NAND_PAGE
    finally:
        q.close()

    with open(image, "rb") as f:
        f.seek(0)
        assert f.read(64 * NAND_STRIDE) == b"\xff" * (64 * NAND_STRIDE)
    print("PASS test_nand_persistence")


def snf_cmd(q, page, op):
    q.writeq(SNF_BASE + SNF_MAC_OUTL, 4)
    for i, b in enumerate((op, (page >> 16) & 0xff,
                           (page >> 8) & 0xff, page & 0xff)):
        q.writeb(SNF_BASE + SNF_GPRAM + i, b)
    q.writeq(SNF_BASE + SNF_MAC_CTL, 0x0c)


def nfi_to_guest(q, addr):
    q.writeq(NFI_BASE + NFI_CNFG, 1)
    q.writeq(NFI_BASE + NFI_CON, 0x200)
    q.writeq(NFI_BASE + NFI_STRADDR, addr)
    q.writeq(NFI_BASE + NFI_STRDATA, 1)
    q.clock_step()


def test_nand_data_only_persistence(qemu, bootrom, log_dir):
    image = os.path.join(log_dir, "nand-data-only.img")
    make_data_only_nand(image)

    page = 1
    data = bytes((i * 5 + 1) & 0xff for i in range(NAND_PAGE))
    oob = bytearray(b"\xff" * NAND_OOB)
    oob[8:12] = struct.pack("<I", zlib.crc32(data) & 0xffffffff)

    q = QTest(qemu, bootrom,
              ["-drive", f"if=none,id=nand,format=raw,file={image}"],
              os.path.join(log_dir, "dataonly1.log"))
    try:
        nand_prog_load(q, 0, data)
        nand_prog_load(q, NAND_PAGE, bytes(oob))
        nand_prog_exec(q, page)
    finally:
        q.close()

    with open(image, "rb") as f:
        f.seek(page * NAND_PAGE)
        assert f.read(NAND_PAGE) == data

    q = QTest(qemu, bootrom,
              ["-drive", f"if=none,id=nand,format=raw,file={image}"],
              os.path.join(log_dir, "dataonly2.log"))
    try:
        nand_load_page(q, page)
        assert nand_read_cache(q, 0, NAND_PAGE) == data
        nand_erase_block(q, page)
    finally:
        q.close()

    with open(image, "rb") as f:
        assert f.read() == b"\xff" * (8 * NAND_PAGE)
    print("PASS test_nand_data_only_persistence")


def test_nand_snfi_persistence(qemu, bootrom, log_dir):
    image = os.path.join(log_dir, "nand-snfi.img")
    make_packed_nand(image)

    page = 2
    data = bytes((i * 11 + 5) & 0xff for i in range(NAND_PAGE))
    oob = bytearray(b"\xff" * NAND_OOB)
    oob[8:12] = struct.pack("<I", zlib.crc32(data) & 0xffffffff)
    payload = data + bytes(oob)

    q = QTest(qemu, bootrom,
              ["-drive", f"if=none,id=nand,format=raw,file={image}"],
              os.path.join(log_dir, "snfi1.log"))
    try:
        q.memwrite(RAM_BASE, payload)
        nfi_to_guest(q, RAM_BASE)
        snf_cmd(q, page, 0x10)
        nand_load_page(q, page)
        assert nand_read_cache(q, 0, NAND_PAGE) == data
        assert nand_read_cache(q, NAND_PAGE, NAND_OOB) == bytes(oob)
    finally:
        q.close()

    with open(image, "rb") as f:
        f.seek(page * NAND_STRIDE)
        assert f.read(NAND_STRIDE) == payload

    q = QTest(qemu, bootrom,
              ["-drive", f"if=none,id=nand,format=raw,file={image}"],
              os.path.join(log_dir, "snfi2.log"))
    try:
        nand_load_page(q, page)
        assert nand_read_cache(q, 0, NAND_PAGE) == data
        snf_cmd(q, page, 0xd8)
        nand_load_page(q, page)
        assert nand_read_cache(q, 0, NAND_PAGE) == b"\xff" * NAND_PAGE
    finally:
        q.close()

    with open(image, "rb") as f:
        assert f.read(64 * NAND_STRIDE) == b"\xff" * (64 * NAND_STRIDE)
    print("PASS test_nand_snfi_persistence")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("qemu", nargs="?", default="./build/qemu-system-aarch64")
    ap.add_argument("--bootrom", default="openwrt-one/out/bootrom.bin")
    args = ap.parse_args()
    if not os.path.exists(args.bootrom):
        raise SystemExit(f"missing bootrom: {args.bootrom} (run build-boot-files.sh first)")

    with tempfile.TemporaryDirectory(prefix="mt7981-flash-tests-") as tmp:
        test_spi_nor_write_erase(args.qemu, args.bootrom, tmp)
        test_nand_persistence(args.qemu, args.bootrom, tmp)
        test_nand_data_only_persistence(args.qemu, args.bootrom, tmp)
        test_nand_snfi_persistence(args.qemu, args.bootrom, tmp)
    print("All MT7981 flash tests passed")


if __name__ == "__main__":
    main()
