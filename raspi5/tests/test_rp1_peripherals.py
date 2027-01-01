#!/usr/bin/env python3
"""QTest coverage for RP1 peripherals exposed by the raspi5 machine."""

import argparse
import os
import socket
import subprocess
import tempfile


class QTest:
    def __init__(self, qemu, log_path):
        self.tmp = tempfile.TemporaryDirectory(prefix="raspi5-rp1-qtest-")
        sock_path = os.path.join(self.tmp.name, "qtest.sock")
        srv = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
        srv.bind(sock_path)
        srv.listen(1)
        args = [
            qemu, "-M", "raspi5", "-accel", "qtest",
            "-display", "none", "-serial", "none", "-monitor", "none",
            "-kernel", "/dev/null", "-qtest", "unix:" + sock_path,
        ]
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

    def writel(self, addr, val):
        self._cmd(f"writel 0x{addr:x} 0x{val:x}")

    def readl(self, addr):
        return int(self._cmd(f"readl 0x{addr:x}"), 0)


I2C0_BASE = 0x1f00070000
I2C_STRIDE = 0x4000
UART0_BASE = 0x1f00030000
UART_STRIDE = 0x4000
SPI_BASE = 0x1f00050000
SPI_STRIDE = 0x4000
SPI8_BASE = 0x1f0004c000
PWM0_BASE = 0x1f00098000
PWM1_BASE = 0x1f0009c000
ADC_BASE = 0x1f000c8000
GPIO_CTRL_BASE = 0x1f000d0000
GPIO_RIO_BASE = 0x1f000e0000
GPIO_PADS_BASE = 0x1f000f0000
PCIE_ECAM_BASE = 0x40000000
PCIE_MMIO_BASE = 0x50000000


def test_pcie(q, tmp):
    assert q.readl(PCIE_ECAM_BASE + 0x000) == 0x00081b36  # gpex root
    endpoint = PCIE_ECAM_BASE + 0x8000
    assert q.readl(endpoint + 0x000) == 0x00011de4  # RP1 C0 stub
    assert (q.readl(endpoint + 0x008) & 0xff) == 2  # revision C0

    q.writel(endpoint + 0x10, 0xffffffff)
    assert q.readl(endpoint + 0x10) == 0xfffff000

    q.writel(endpoint + 0x14, 0xffffffff)
    assert q.readl(endpoint + 0x14) == 0xfff00000

    q.writel(endpoint + 0x10, PCIE_MMIO_BASE)
    q.writel(endpoint + 0x14, PCIE_MMIO_BASE + 0x100000)
    q.writel(endpoint + 0x04, 0x0002)
    assert q.readl(PCIE_MMIO_BASE + 0x000) == 0x52503100
    assert q.readl(PCIE_MMIO_BASE + 0x004) == 1
    assert q.readl(PCIE_MMIO_BASE + 0x100000 + 0x000) == 0x20001927
    print("PASS test_pcie")


def test_rp1_i2c(q, tmp):
    for i in range(7):
        base = I2C0_BASE + i * I2C_STRIDE
        marker = 0x40 + i
        q.writel(base + 0x14, marker)
        assert q.readl(base + 0x14) == marker, f"I2C{i} register not mapped"
    print("PASS test_rp1_i2c")


def test_rp1_uart(q, tmp):
    for i in range(6):
        base = UART0_BASE + i * UART_STRIDE
        q.writel(base + 0x24, 0x1200 + i)
        assert q.readl(base + 0x24) == 0x1200 + i, f"UART{i} not mapped"
    print("PASS test_rp1_uart")


def test_rp1_spi(q, tmp):
    bases = [SPI8_BASE] + [SPI_BASE + i * SPI_STRIDE for i in range(8)]
    for i, base in enumerate(bases):
        assert q.readl(base + 0x5c) == 0x3330322a, f"SPI{i} version mismatch"
        assert q.readl(base + 0x28) == 0x6, f"SPI{i} status mismatch"
        q.writel(base + 0x00, 0x12340000 | i)
        assert q.readl(base + 0x00) == 0x12340000 | i
        q.writel(base + 0x18, 7)
        assert q.readl(base + 0x18) == 7
        q.writel(base + 0x10, 0x3)
        assert q.readl(base + 0x10) == 0x3
    print("PASS test_rp1_spi")


def test_rp1_pwm(q, tmp):
    for base in (PWM0_BASE, PWM1_BASE):
        for ch in range(4):
            q.writel(base + 0x14 + ch * 16, 0x101)
            q.writel(base + 0x18 + ch * 16, 1000 + ch)
            q.writel(base + 0x20 + ch * 16, 250 + ch)
            assert q.readl(base + 0x14 + ch * 16) == 0x101
            assert q.readl(base + 0x18 + ch * 16) == 1000 + ch
            assert q.readl(base + 0x20 + ch * 16) == 250 + ch
        q.writel(base + 0x00, 0x8000000f)
        assert q.readl(base + 0x00) == 0x0f
    print("PASS test_rp1_pwm")


def _adc_read_channel(q, channel):
    q.writel(ADC_BASE + 0x3000, 0x7 << 12)
    q.writel(ADC_BASE + 0x2000, channel << 12)
    q.writel(ADC_BASE + 0x2000, 0x4)
    cs = q.readl(ADC_BASE + 0x00)
    assert cs & 0x100, "ADC conversion not ready"
    assert not (cs & 0x200), "ADC conversion error"
    return q.readl(ADC_BASE + 0x04)


def test_rp1_adc(q, tmp):
    q.writel(ADC_BASE + 0x00, 0x401)
    assert q.readl(ADC_BASE + 0x00) & 0x101 == 0x101
    expected = [0x800, 0x400, 0x200, 0x100, 876]
    for channel, value in enumerate(expected):
        got = _adc_read_channel(q, channel)
        assert got == value, f"ADC channel {channel}: got {got:#x}"
    q.writel(ADC_BASE + 0x18, 0x1f)
    assert q.readl(ADC_BASE + 0x18) == 0x1f
    q.writel(ADC_BASE + 0x3000 + 0x18, 0x0f)
    assert q.readl(ADC_BASE + 0x18) == 0x10
    print("PASS test_rp1_adc")


def test_rp1_gpio(q, tmp):
    for bank_off in (0x0000, 0x4000, 0x8000):
        assert q.readl(GPIO_CTRL_BASE + bank_off + 0x4) & 0x1f == 5

    q.writel(GPIO_RIO_BASE + 0x2000, 1)
    assert q.readl(GPIO_RIO_BASE + 0x0008) & 1
    q.writel(GPIO_RIO_BASE + 0x3000, 1)
    assert not (q.readl(GPIO_RIO_BASE + 0x0008) & 1)

    q.writel(GPIO_RIO_BASE + 0x2004, 1 << 3)
    assert q.readl(GPIO_RIO_BASE + 0x0004) == (1 << 3)
    q.writel(GPIO_RIO_BASE + 0x3004, 1 << 3)
    assert q.readl(GPIO_RIO_BASE + 0x0004) == 0

    q.writel(GPIO_RIO_BASE + 0x4000 + 0x2000, 1 << 5)
    assert q.readl(GPIO_RIO_BASE + 0x4000 + 0x0008) == (1 << 5)
    q.writel(GPIO_RIO_BASE + 0x8000 + 0x2000, 1 << 7)
    assert q.readl(GPIO_RIO_BASE + 0x8000 + 0x0008) == (1 << 7)

    q.writel(GPIO_PADS_BASE + 0x0004, 0xaa55)
    assert q.readl(GPIO_PADS_BASE + 0x0004) == 0xaa55
    q.writel(GPIO_PADS_BASE + 0x4004, 0x55aa)
    assert q.readl(GPIO_PADS_BASE + 0x4004) == 0x55aa
    print("PASS test_rp1_gpio")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("qemu", nargs="?", default="./build/qemu-system-aarch64")
    args = ap.parse_args()

    with tempfile.TemporaryDirectory(prefix="raspi5-rp1-tests-") as tmp:
        q = QTest(args.qemu, os.path.join(tmp, "qemu.log"))
        try:
            test_rp1_i2c(q, tmp)
            test_rp1_uart(q, tmp)
            test_rp1_spi(q, tmp)
            test_rp1_pwm(q, tmp)
            test_rp1_adc(q, tmp)
            test_rp1_gpio(q, tmp)
            test_pcie(q, tmp)
        finally:
            q.close()
    print("All RP1 peripheral tests passed")


if __name__ == "__main__":
    main()
