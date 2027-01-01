# HexWitch Simulator QEMU（OpenWrt One / MT7981B 虚拟开发板）

基于 QEMU 11.1.4 的 ARM64 虚拟开发板设备模型源码，用于在 PC 上运行 OpenWrt One（MT7981B）、GL-MT6000（MT7986A）、BPI-R4（MT7988A）和 Raspberry Pi 5（BCM2712/RP1）固件，适合 OpenWrt / 嵌入式学习、驱动实验、固件开发和自动化回归。

> **成品一键体验 / Windows 安装包 / 完整教程与实验：https://embedai.com.cn/openwrt-one**
>
> 不用买开发板，点击就可以学 OpenWrt One。这里只放 QEMU 机器/设备模型源码；安装包、Web UI、控制服务、launcher 和固件资产不在本仓库。

## 抖音扫码关注「南极熊」

更多 OpenWrt One 虚拟开发板、嵌入式教程和更新视频会第一时间发在抖音（抖音号 73630940149）：

<p align="left">
  <img src="docs/assets/douyin-qr.png" alt="抖音二维码：南极熊" width="180" />
</p>

- 官网 / 安装包 / 教程：**https://embedai.com.cn/openwrt-one**
- 产品动态与视频：抖音「南极熊」；官网视频页：**https://embedai.com.cn/videos/openwrt-one-overview**

## 支持机型

| 机器 (`-M`) | 平台 | 主要设备模型 |
| --- | --- | --- |
| `openwrt-one` | MediaTek MT7981B (2× Cortex-A53, 1GiB) | GICv3、UART、SPI-NAND/NOR、NFI/SNFI/SPIM、I2C + PCF8563 RTC、xHCI、PCIe host、Ethernet (QDMA/PDMA + SLIRP WAN/LAN + EN8811H/内部 PHY)、eFuse、**MT7981 AFE (eTDM/I2S) + WM8960 音频** |
| `gl-mt6000` (别名 `mt7986`) | MediaTek MT7986A | MT7981 系列的 MT7986 变体、eMMC/MSDC、U-Boot → Linux 启动链 |
| `bpi-r4` (别名 `mt7988`) | MediaTek MT7988A (4× Cortex-A72, 2GiB) | 同上 + MT7988 差异、eMMC、FIT 启动 |
| `raspi5` | Broadcom BCM2712 + RP1 | UART、SDHCI、PM/WDT、RNG、GPIO/pinctrl、xHCI、RP1 PCIe 枚举、UART/I2C/SPI/PWM/ADC 等教学外设 |

## OpenWrt One 启动

设备模型不包含固件和 BootROM 二进制，需要自备：

- `-bios bootrom.bin`：可从 `openwrt-one/bootrom/` 源码构建（参考 `openwrt-one/scripts/build-boot-files.sh`）
- `-drive if=none,id=nand,format=raw,file=snand-factory.bin`：OpenWrt 官方 OpenWrt One `snand-factory.bin`（raw 数据页 2048B 可直接使用），或旧 packed NAND 镜像
- 串口：`-serial mon:stdio` / `-nographic` / `-serial tcp:127.0.0.1:PORT,server=on,wait=on`

```sh
qemu-system-aarch64 -M openwrt-one -nographic \
  -bios bootrom.bin \
  -drive if=none,id=nand,format=raw,file=openwrt-mediatek-filogic-openwrt_one-snand-factory.bin \
  -netdev user,id=wan,net=10.0.2.0/24,host=10.0.2.2,dhcpstart=10.0.2.15 \
  -netdev user,id=lan,net=192.168.1.0/24,host=192.168.1.2,dhcpstart=192.168.1.100
```

### 虚拟音频（MT7981 AFE/eTDM/I2S + WM8960）

```sh
# 默认关闭（等同原板，无声卡）
qemu-system-aarch64 -M openwrt-one ...

# 打开虚拟声卡：模拟 MT7981 AFE (0x11210000, IRQ 106) + WM8960 (I2C 0x1a)
-M openwrt-one,audio=on -audio none,id=audio0        # 静音限速
-M openwrt-one,audio=on -audio wav,id=audio0,path=out.wav   # 播放录成 WAV
-M openwrt-one,audio=on -audio dsound,id=audio0      # Windows 宿主声卡
```

寄存器语义对齐 Linux 6.18 `sound/soc/mediatek/mt7986/` 与原版 `wm8960` 驱动。详见 [`openwrt-one/docs/audio.md`](openwrt-one/docs/audio.md)；设备树参考 [`openwrt-one/dts/openwrt-one-audio.dts`](openwrt-one/dts/openwrt-one-audio.dts)。

## 构建

依赖：QEMU 常规构建依赖（glib、pixman、ninja、meson、python3、flex、bison、dtc 等）；网络功能需要 libslirp（`-Dslirp=enabled`）。

Linux:

```sh
mkdir build && cd build
../configure --target-list=aarch64-softmmu \
  --disable-docs --disable-gtk --disable-sdl --disable-vnc --disable-spice \
  --disable-opengl --disable-tools --disable-werror --enable-slirp
ninja qemu-system-aarch64
```

Windows MinGW（MSYS2 `mingw64`）：

```sh
../configure --target-list=aarch64-softmmu \
  --disable-docs --disable-gtk --disable-sdl --disable-vnc --disable-spice \
  --disable-opengl --disable-tools --disable-werror --disable-curl \
  --disable-brlapi --disable-curses --enable-slirp
ninja qemu-system-aarch64
```

只编译某类机型可加 `-Dhexwitch_machine=openwrt-one` 或 `-Dhexwitch_machine=raspi5`（默认 `all`）。

## 文档

- [`openwrt-one/docs/registers.md`](openwrt-one/docs/registers.md)：NFI/SNFI/SPIM 寄存器与 NAND 模型说明
- [`openwrt-one/docs/pitfalls.md`](openwrt-one/docs/pitfalls.md)：启动链/设备模型踩坑记录
- [`openwrt-one/docs/routing-decision-lab.md`](openwrt-one/docs/routing-decision-lab.md)：路由决策实验素材
- [`openwrt-one/docs/audio.md`](openwrt-one/docs/audio.md)：MT7981 AFE + WM8960 音频模型
- [`raspi5/README.md`](raspi5/README.md)：Raspberry Pi 5 教学外设模型
- [`openwrt-one/tests/`](openwrt-one/tests/)：MT7981 Flash / xHCI 设备测试

## 协议与致谢

本项目基于 [QEMU](https://www.qemu.org/) 11.1.4，按 **GNU General Public License v2 (GPL-2.0)** 发布；原始 QEMU 版权归其作者所有，详见 `COPYING` / `LICENSE`。新增的 HexWitch 设备模型同样以 GPL-2.0-or-later 发布。

> 商标与产品：HexWitch Simulator 为第三方虚拟开发板项目，与 OpenWrt、MediaTek、Raspberry Pi 官方无隶属关系；OpenWrt 为 OpenWrt 项目商标。
