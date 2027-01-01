# raspi5 — Raspberry Pi 5 (BCM2712) 教学仿真机

基于 QEMU v11.1.4 fork 新增的 `raspi5` machine。

## 目标与优先级（教学优先，CI/回归作为质量保障）

- **第一目标：教学**——面向个人学习、毕业设计、课程实验和教师演示；能启动官方 Raspberry Pi OS / OpenWrt / Ubuntu / Alpine，观察真实 Linux 启动链、驱动 probe 和 RP1/BCM2712 外设模型。
- **第二目标：可重复回归**——构建、qtest、启动冒烟和驱动 probe 日志必须快速、确定，保证教学环境不因改动回退。
- **教学达标线**：RP1 外设以平台设备直连暴露 + 寄存器级模型 + qtest 覆盖 + 启动日志可断言；配套实验/文章/题库能在网站上复现。
- **不作为教学必需项**：完整 RP1 PCIe 南桥传输本体、BCM2712 PCIe root complex、RP1 MFD/MSI-X 重构、SPI 真实收发、PWM 波形、ADC FIFO/DMA、GPIO 外部电平、I2S/DSI/CSI。
- 上述非必需项只有出现明确课程/演示需求时才投入，不作为当前验收条件。

## 已实现

- 4 × Cortex-A76（默认 4 核，可 1–4 核）
- 1 GiB RAM（默认，位于 `0x0`，可用 `-m` 调整）
- GIC-400 / GICv2 @ `0x7fff9000`（GICD `0x7fff9000`、GICC `0x7fffa000`、GICH `0x7fffc000`、GICV `0x7fffe000`）
- PL011 UART10 @ `0x7d001000`，SPI 121
- ARM generic timer、PSCI SMC（`-smp 4` 可启动全部 4 核）
- BCM2712 SDHCI（`brcm,bcm2712-sdhci`）与最小 pinctrl 桩，可从 SD 卡镜像读取分区并挂载 rootfs
- `config.txt` 解析 `kernel`/`initramfs`/`cmdline`/`device_tree`/`dtparam`/`dtoverlay`（`device_tree=` 可从 SD 加载替换 DTB）
- GIC SPI 中断连线（PL011 SPI 121、SDHCI SPI 273）
- 最小 EEPROM 启动桩：从 SD 卡 FAT 启动分区读取 `config.txt`/`cmdline.txt`/kernel/initramfs，自动加载内嵌最小 DTB，直接 `-drive file=... if=sd` 启动镜像（不传 `-kernel`）
- BCM2712 PM/watchdog：`brcm,bcm2712-pm` + `brcm,bcm2835-pm-wdt`，Linux 注册 `watchdog0`
- BCM2712 RNG200：`brcm,bcm2711-rng200`，Linux 注册 hwrng 并初始化 crng
- BCM2712 AVS monitor / thermal：`brcm,bcm2711-avs-monitor` syscon + `brcm,bcm2711-thermal`，Linux 注册 `cpu-thermal` 热区
- BCM2712 BRCMSTB GPIO：主 GPIO 与 AON GPIO 两组，Linux 识别 4 个 gpiochip
- RP1 Ethernet IP 直连模型：`cadence_gem` @ `0x1f00100000` + 虚拟 `raspberrypi,rp1-gem` 节点，Linux `macb` 驱动注册 `eth0`，支持 QEMU `-nic user,model=cadence_gem` 真实收发
- RP1 USB Host 直连模型：`sysbus-xhci` @ `0x1f00200000` + `generic-xhci` 节点，Linux `xhci-hcd` 注册 USB 2.0/3.0 root hub
- RP1 UART0–UART5 直连模型：`pl011` @ `0x1f00030000 + n*0x4000`，Linux 注册 `ttyAMA1`–`ttyAMA6`（`ttyAMA0` 仍是 BCM2712 UART10 控制台）
- RP1 I2C0–I2C6 直连模型：`snps,designware-i2c` @ `0x1f00070000 + n*0x4000`，I2C0 挂 `pcf8563` RTC，其余 6 路为空总线
- RP1 SPI0–SPI8 寄存器模型：`snps,dw-apb-ssi` @ `0x1f0004c000`（SPI8）与 `0x1f00050000 + n*0x4000`（SPI0–SPI7）；SPI0–3/5/6/8 作为主机控制器暴露，SPI4/7 为从机（DT disabled）；未模拟真实 SPI 收发、FIFO 数据和 DMA
- RP1 PWM0/PWM1 寄存器模型：`raspberrypi,rp1-pwm` @ `0x1f00098000`/`0x1f0009c000`，各 4 通道，支持 Linux `pwm-rp1` probe 与寄存器配置；未模拟实际波形输出
- RP1 ADC 寄存器模型：`raspberrypi,rp1-adc` @ `0x1f000c8000`，支持 Linux `rp1-adc` hwmon probe、SET/CLR 别名窗口和 4 路输入 + 温度通道固定采样值；未模拟 FIFO/DMA/中断
- RP1 GPIO/pinctrl 寄存器模型：3 个 bank（54 GPIO）、GPIO/RIO/PADS 三个窗口，支持 Linux `pinctrl-rp1` probe 与基本输出/方向/回读；未模拟外部 pin 电平和 GPIO 中断
- 最小 PCIe 枚举模型（教学辅助）：`pci-host-ecam-generic` ECAM @ `0x40000000`（1 MiB）、MMIO @ `0x50000000`（128 MiB）、PIO @ `0x5f000000`，INTx 接 GIC 310–313；挂一个 RP1 C0 endpoint stub（`1de4:0001` rev 2，BAR0 4 KiB / BAR1 1 MiB，BAR1 暴露 SYSINFO chip_id）；不含 MSI-X、时钟/复位和 RP1 MFD 子设备创建，RP1 外设仍走直连平台设备
- 最小显示：DTB 提供 `simple-framebuffer`（1024×768×32，`reserved-memory no-map` @ `0x3e000000`），Linux 注册 `/dev/fb0`（`/proc/fb` 可见 `0 simple`）；不模拟 GPU 渲染/VideoCore
- 仍支持调试用直接内核启动：`-kernel Image -initrd initramfs -dtb raspi5-qemu.dtb`
- RP1 外设回归测试：`python3 raspi5/tests/test_rp1_peripherals.py ./build/qemu-system-aarch64`（覆盖 UART0–5、I2C0–6、SPI0–8、PWM0/1、ADC、GPIO、最小 PCIe）

## 尚未实现（按 CI 优先级分类）

### 教学非必需，暂不投入

- RP1 PCIe 南桥传输本体：已提供最小 ECAM host + RP1 endpoint stub 用于枚举教学，但 RP1 外设（UART0–5 / Ethernet / USB / I2C0–6 / SPI / PWM / ADC / GPIO）仍以 CPU 直连平台设备暴露；未模拟真实 BCM2712 PCIe RC 寄存器、RP1 MSI-X、RP1 MFD 子设备创建
- 真实 BCM2712 PCIe 控制器（当前 DTB 使用通用 ECAM host，不绑定 `pcie-brcmstb`）
- 其余 RP1 外设：I2S、音频输入/输出、SDIO clk、PIO、DMA、时钟/复位控制器、DSI/CSI 显示等
- 显示 GPU/VideoCore、Wi-Fi、蓝牙、摄像头
- 真实 BCM2712 外设寄存器全集

### 已知简化（影响范围已限定）

- 真实 RPi5 SPI EEPROM/VideoCore 固件二进制执行：官方 `pieeprom.bin` 运行在 VideoCore/VPU，不能由 `Cortex-A76` 直接执行；当前用主机侧最小启动桩模拟它“读 FAT 启动分区、加载 kernel/initramfs/cmdline”的可观察行为
- SPI 仅寄存器模型，不含真实收发/FIFO/DMA；PWM 不含波形输出；ADC 不含 FIFO/DMA/中断；GPIO 不含外部电平与真实中断触发

## 构建与验证

```sh
cd build11 && ninja -j2 qemu-system-aarch64
dtc -I dts -O dtb -o raspi5-qemu.dtb raspi5/dts/raspi5-qemu.dts
./build11/qemu-system-aarch64 -M raspi5 -m 512M -smp 4 -nographic \
  -kernel /path/to/Image \
  -initrd /path/to/initramfs.cpio.gz \
  -dtb raspi5-qemu.dtb \
  -append "console=ttyAMA0 earlycon=pl011,0x7d001000"
```

实测内核日志（Linux 6.18.19-yocto-standard）：

```text
SMP: Total of 4 processors activated.
Run /init as init process
RASPI5: initramfs reached, 4x A76 + GICv2 + PL011 live
```

## Linux + busybox 交互 shell（已突破）

在最小 rootfs 中放置静态 `/init`（`rootfs/init-uartsh.c`）：它通过 `/dev/mem` 映射 PL011
（`0x7d001000`）直接连到 `/bin/sh` 的管道，凑合绕过尚未 probe 成功的 ttyAMA0 驱动。用
OpenWrt initramfs 的 aarch64 busybox rootfs 实测：

```text
SMP: Total of 4 processors activated.
六角 RPi5 minimal rootfs: Linux 4x Cortex-A76 + busybox shell ready
echo RASPI5_SHELL_OK; uname -m; grep -c ^processor /proc/cpuinfo
RASPI5_SHELL_OK
aarch64
4
[    6.088475] reboot: Power down
```

重新打包 initramfs：`raspi5/scripts/mk-initramfs.sh <rootfs目录> out.cpio.gz`，启动命令加
`-initrd out.cpio.gz`；`poweroff -f` 可正常关机。

## 官方 Raspberry Pi OS 镜像启动（已到登录提示符）

已用官方 **Raspberry Pi OS Lite 2026-12-22 (Debian 13 trixie, arm64)** 的内核
`kernel_2712.img`（6.18.65+rpt-rpi-2712）与根文件系统在 `raspi5` 上启动到：

```text
Welcome to Debian GNU/Linux 13 (trixie)!
...
[  OK  ] Started serial-getty@ttyAMA0.service - Serial Getty on ttyAMA0.
...
Debian GNU/Linux 13 raspberrypi ttyAMA0
raspberrypi login:
```

实现要点：

- CPU/RAM：修复 BCM2712 内存布局，低端 1GiB 映射到 `0x0`，其余内存映射到
  `0x100000000`（通过 `modify_dtb` 增加第二个 memory 节点），因此 `-m 4096M` 可用。
- 串口：DTS 增加 `arm,primecell-periphid = <0x00341011>` 和固定时钟，Linux 真正
  probe 出 `ttyAMA0`，不再需要 `/dev/mem` 桥接即可作为 systemd 串口控制台。
- 根文件系统：把官方 rootfs 打包为 initramfs（保留官方 systemd 用户态），加
  `/init -> sbin/init`，去掉 `/etc/fstab` 里依赖 SD 分区的挂载项，内核参数
  `rootfstype=ramfs` 以避免 ramfs 50% 大小限制，`-m 4096M` 启动：
  ```sh
  qemu-system-aarch64 -M raspi5 -m 4096M -smp 4 -nographic     -kernel kernel_2712.img -initrd raspios-root-init.cpio.gz     -dtb raspi5-qemu.dtb     -append "console=ttyAMA0 earlycon=pl011,0x7d001000 rw rootfstype=ramfs"
  ```
- 说明：这是通过 `-kernel/-initrd` 启动官方内核和官方 rootfs；还没有走 SPI EEPROM
  BootROM/VideoCore 固件和真实 SD 卡路径。`raspi5.c` 已加入 SDHCI 控制器骨架，但
  当前 DTB 暂未启用（官方 `sdhci-brcmstb` 驱动会走 pinctrl 查找，缺少对应 pinctrl 节点）。
  后续继续补 SDHCI/pinctrl 与 RP1。

## OpenWrt 24.10.0 官方镜像启动（已到 root shell）

使用 OpenWrt 官方 `bcm27xx/bcm2712` 的 `rpi-5` squashfs factory 镜像，经 SDHCI 挂载根文件系统并运行 procd：

```sh
./raspi5/scripts/mk-openwrt-sd.sh \
  openwrt-24.10.0-bcm27xx-bcm2712-rpi-5-squashfs-factory.img.gz owrt-rpi5.img
dtc -I dts -O dtb -o raspi5-qemu.dtb raspi5/dts/raspi5-qemu.dts
./build11/qemu-system-aarch64 -M raspi5 -m 1024M -smp 4 -nographic \
  -kernel /path/to/kernel_2712.img -dtb raspi5-qemu.dtb \
  -append "console=ttyAMA0 earlycon=pl011,0x7d001000 root=PARTUUID=<partuuid>-02 rootfstype=squashfs,ext4 rootwait" \
  -drive file=owrt-rpi5.img,format=raw,if=sd
```

`kernel_2712.img`、`cmdline.txt`、`partuuid.txt` 从镜像的第一个 FAT 分区提取。验证输出：

```text
mmc0: SDHCI controller on 1000fff000.mmc [1000fff000.mmc] using PIO
mmc0: new high speed SD card at address ...
mmcblk0: p1 p2
VFS: Mounted root (squashfs filesystem) readonly on device 179:2.
procd: - init -
BusyBox v1.36.1 ... OpenWrt 24.10.0, r28427-6df0e3d02a
root@OpenWrt:~# uname -a
Linux OpenWrt 6.6.73 ... aarch64 GNU/Linux
root@OpenWrt:~# grep -c ^processor /proc/cpuinfo
4
```

说明：SD 卡镜像大小需为 2 的幂（`prepare-sd-image.sh`/`mk-openwrt-sd.sh` 会补齐），这是 QEMU SD 卡模型的限制。也支持不传 `-kernel`，直接从 SD 镜像启动（见下文“直接刷 SD 镜像启动”）。官方 `pieeprom.bin` 运行在 VideoCore/VPU，当前仍不是二进制级模拟；RP1（以太网/USB/GPIO）、Wi-Fi、显示等外设也仍未建模，因此网络和无线功能不可用。

## 多镜像兼容性验证（2026-12-24）

统一使用 `raspi5/dts/raspi5-qemu.dts` 生成的最小虚拟 DTB、直接 `-kernel` 加载各发行版内核，并把根文件系统镜像挂到 SDHCI 上启动：

| 镜像 | 版本 / 内核 | 验证结果 |
| --- | --- | --- |
| Raspberry Pi OS Lite 64-bit | 2026-12-22 / 6.18.65+rpt-rpi-2712 | 官方 rootfs 以 initramfs 启动到 `raspberrypi login:`，systemd 与 `ttyAMA0` getty 正常 |
| OpenWrt | 24.10.0 bcm2712 rpi-5 / 6.6.73 | SDHCI 挂载 squashfs rootfs + ext4 overlay，到 `root@OpenWrt:~#`（4 核，aarch64） |
| Alpine Linux | 3.22.8 aarch64 RPi / 6.12.115-0-rpi | 走 initramfs 安装 rootfs、OpenRC 启动完成，到 `localhost login:` |
| DietPi | RPi5 ARMv8 Trixie / 6.18.60+rpt-rpi-2712 | systemd 启动，`mmcblk0p1/p2` 识别、root 挂载、DietPi-FirstBoot 首次配置运行中 |
| Ubuntu Server | 24.04.3 LTS arm64+raspi / 6.8.0-1031-raspi | 挂载 `/dev/mmcblk0p2` 到 `/`，systemd 启动进入 Ubuntu 24.04.3 LTS |
| LibreELEC | 12.2.1 RPi5.aarch64 / 6.12.56 | SDHCI 识别 p1/p2，initramfs 启动到 LibreELEC 12.2.1 用户态并执行首次启动分区扩容 |

说明：以上镜像均已验证 `-kernel` 直启，并另外用无 `-kernel` 的 `-drive if=sd` 直接启动验证了 OpenWrt、DietPi、Alpine、Ubuntu、LibreELEC 和 Raspberry Pi OS（结果见下文）；真实 SPI EEPROM 固件二进制仍未模拟。SD 卡镜像需补齐为 2 的幂大小。较新的 Linux 6.18 内核要求 `brcm,bcm2712c0-pinctrl`（旧 6.6 也接受），已在虚拟 DTB 中使用该兼容串。

## 直接刷 SD 镜像启动（无需 `-kernel`）

`raspi5` 内置最小 EEPROM 启动桩：从 `-drive if=sd` 的 FAT12/16/32 启动分区读取 `config.txt`（支持 `kernel=`、`initramfs`、`cmdline=`）、`cmdline.txt`、kernel 与可选 initramfs，使用内嵌最小 DTB 调用 QEMU ARM loader。`cmdline` 会去掉原镜像的 `console=`/`quiet` 并追加 `console=ttyAMA0,115200 earlycon=pl011,0x7d001000`，方便串口验证。

```sh
# 把官方镜像（支持 .gz/.xz/raw）补齐到 2 的幂大小
./raspi5/scripts/prepare-sd-image.sh \
  openwrt-24.10.0-bcm27xx-bcm2712-rpi-5-squashfs-factory.img.gz owrt-rpi5.img
./build11/qemu-system-aarch64 -M raspi5 -m 1024M -smp 4 -nographic \
  -drive file=owrt-rpi5.img,format=raw,if=sd
```

实测直接 SD 启动结果：

- OpenWrt 24.10.0：`-drive file=... if=sd` 启动到 `root@OpenWrt:~#`，`uname -m`=`aarch64`，4 核
- DietPi Trixie：直接启动到 ext4 rootfs 与 systemd（首次启动仍会跑 DietPi-FirstBoot）
- Alpine 3.22.8：直接启动 initramfs 并进入 Alpine Init/rootfs 安装流程
- Ubuntu Server 24.04.3：直接加载 vmlinuz + initrd.img，挂载 ext4 rootfs 并启动 systemd
- LibreELEC 12.2.1：直接加载 kernel.img，进入 LibreELEC init（安静启动/首次分区扩容）
- Raspberry Pi OS Lite 2026-12-22：直接加载 kernel_2712.img + initramfs_2712，挂载 ext4 rootfs 并进入 systemd first boot

调试时仍可传 `-kernel/-dtb/-append` 覆盖自动启动桩路径；`-dtb` 可替换内嵌 DTB。内嵌 DTB 由 `raspi5/dts/raspi5-qemu.dts` 生成，修改 DTS 后运行 `./raspi5/scripts/gen-dtb-inc.sh` 更新 `hw/arm/raspi5-dtb.inc`。

## 片上外设 probe 验证（2026-12-27）

在 DietPi RPi5 ARMv8 Trixie（Linux 6.18.60+rpt-rpi-2712）直接 SD 启动后验证：

```text
iproc-rng200 7d208000.rng: hwrng registered
random: crng init done
bcm2835-power bcm2835-power: Broadcom BCM2835 power domains driver
bcm2835-wdt bcm2835-wdt: Broadcom BCM2835 watchdog timer

/sys/class/thermal/thermal_zone0/type  -> cpu-thermal
/sys/class/thermal/thermal_zone0/temp  -> 65000
/sys/class/watchdog/watchdog0/identity -> Broadcom BCM2835 Watchdog timer
/sys/bus/gpio/devices                  -> gpiochip0 gpiochip1 gpiochip2 gpiochip3
```

以太网验证（`-nic user,model=cadence_gem`）：

```text
macb 1f00100000.ethernet eth0: Cadence GEM rev 0x00020118 at 0x1f00100000 irq 16 (52:54:00:12:34:56)
macb 1f00100000.ethernet eth0: Link is Up - 1Gbps/Full - flow control tx
# ip addr add 10.0.2.15/24 dev eth0; ip route add default via 10.0.2.2
# ping -c 2 10.0.2.2
2 packets transmitted, 2 received, 0% packet loss
```

USB xHCI 验证：

```text
xhci-hcd 1f00200000.usb: xHCI Host Controller
xhci-hcd 1f00200000.usb: new USB bus registered, assigned bus number 1
usb usb1: Product: xHCI Host Controller
xhci-hcd 1f00200000.usb: new USB bus registered, assigned bus number 2
xhci-hcd 1f00200000.usb: Host supports USB 3.0 SuperSpeed
```

RP1 UART0 验证：

```text
1f00030000.serial: ttyAMA1 at MMIO 0x1f00030000 (irq = 15, base_baud = 0) is a PL011 rev3
```

说明：BCM2712 BRCMSTB GPIO 与 RP1 GPIO 目前都提供寄存器存储与中断线连接，尚未模拟外部引脚电平变化；PM 的 poweroff（分区 63）会触发 QEMU 关机；watchdog 定时溢出暂未触发复位。RP1 I2C/GPIO 回归测试：

```sh
python3 raspi5/tests/test_rp1_peripherals.py ./build/qemu-system-aarch64
```
