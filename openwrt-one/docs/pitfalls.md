# OpenWrt One / MT7981 模拟器开发踩坑日志

记录真实 OpenWrt One 固件在 QEMU `openwrt-one` machine 上逐步跑通时遇到的坑。
每条尽量写清：**现象 → 根因 → 修复 → 涉及地址/寄存器 → 验证结果 → 对应提交**。

当前启动进度：

```text
BootROM → 真实 BL2(EL3) → DDR 1024MB / CPU 1300MHz
→ SPI-NAND 128MB → UBI → FIP → BL31 → U-Boot(EL2)
→ Linux 6.18 → initramfs → OpenWrt /init → preinit
```

---

## 1. 真实 BL2 是 EL3 固件

- **现象**：加载真实 OpenWrt One `snand-preloader.bin` 后一执行就异常。
- **根因**：真实 TF-A BL2 运行在 EL3，需要 CPU 提供 EL3；之前 CPU 只开了 EL1。
- **修复**：CPU 创建时 `has_el3=true`。
- **验证**：BL2 打印 `NOTICE: BL2: v2.14.0(release):OpenWrt ...`。
- **提交**：`dd24085`

## 2. 真实 BL2 链接在 L2 SRAM `0x201000`，不是 `0x100000`

- **现象**：把 payload 放到 `0x100000` 跑飞。
- **根因**：MT7981 TF-A 里：
  - `INTER_SRAM = 0x100000`（256KiB）
  - `L2_SRAM_BASE = 0x200000`，大小 `0x80000`（512KiB）
  - `BL2_BASE = 0x201000`
- **修复**：映射 L2 SRAM 区域，BootROM 识别 `SPINAND!` 后把 `0xb00` 起始 payload 拷到 `0x201000` 再跳转。
- **原理**：L2 SRAM 是 CPU cluster 的 L2 cache 被重新配置成 SRAM 使用。
- **提交**：`dd24085`

## 3. UART 高偏移寄存器 Data Abort

- **现象**：BL2 访问 `0x11002024` 等 MTK 扩展寄存器时 Data Abort。
- **根因**：QEMU 16550 只覆盖低 8 个寄存器；MTK UART 窗口 4KiB，还有高偏移控制寄存器。
- **修复**：在 `0x11002000` 放低优先级 4KiB pad（读 0/写忽略），真正 16550 用高优先级覆盖。
- **提交**：`dd24085`

## 4. 双核 Cortex-A53 同时跑 BootROM

- **现象**：两个 CPU 同时写串口/拷 SRAM。
- **根因**：复位后两个核都从 `0x0` 取指。
- **修复**：BootROM 用 `MPIDR_EL1.Aff0` 判断核号，cpu1 进入 `wfi` 停住，cpu0 继续。
- **提交**：`dd24085`

## 5. SNFI 简化模型：5 个寄存器

- **现象**：BootROM 需要从 NAND 读 preloader，但完整 MTK SNFI 寄存器太多。
- **方案**：SNFI/NFI @ `0x11005000` 用 5 寄存器简化协议：
  - `0x00 CTRL`（写 1 触发）
  - `0x04 CMD`
  - `0x08 ADDR`（线性字节地址，页号 = `ADDR / 2048`）
  - `0x0c STATUS`（bit0 ready、bit1 ECC、bit2 write-enable）
  - `0x10 DATA`（2112B 缓存 FIFO）
- **坑**：`ADDR` 是字节地址不是页号；`ADDR % 2112` 才是页内列地址；缓存是 `2048 + 64 OOB = 2112` 字节。
- **文档**：`openwrt-one/docs/registers.md`
- **提交**：`dd24085`、`a8c390f`、`c763ff8`

## 6. DRAMC 状态位不是“固定返回 1”就够

- **现象**：
  ```text
  ERROR: [DramcTriggerRTSWCMD: CH0_RK0] RTSWCMD - 4 timeout!!
  ```
- **根因**：`dram.a` 里 DRAMC 初始化是一串有先后顺序的命令/状态轮询：
  - `0x10234050`：RTSWCMD 触发完成位（bit0）
  - `0x10234120` / `0x10234124`：engine2 完成 + 数据 lane pass mask
  - `0x10234080`：RWOFOEN 队列完成位（bit2）
  - `0x10234170`、`0x10238500`：DDR training / DQS gating 状态
  - `0x102340c8`：另一阶段状态
- **修复**：按驱动轮询顺序给这些状态位最小 ready/pass 响应；DRAMC CHB `0x1024xxxx` 镜像到 CHA `0x1023xxxx`（I/O broadcast 检查）。
- **验证**：`EMI: complex R/W mem test passed`、`DRAM: 1024MB`。
- **提交**：`c09b72a`、`58d9912`

## 7. CPU 频率计返回 0 → `measure value is unexpected`

- **现象**：BL2 报 `ERROR: measure value is unexpected`，后续 CPU 识别失败。
- **根因**：频率计驱动流程：
  - 写 `0x1001b324 = (0x27<<20 | 0x2<<16 | valid)`
  - 写 `0x1001b320 = 0x101`
  - 轮询 `0x1001b320` bit0（应为 0 完成）
  - 读高 16 位为测量值，bit12 为有效标志
- **修复**：读 `0x1001b320` 时根据 `0x1001b324` 的 valid 返回 `(valid << 16) | 0x1000`。
- **验证**：`CPU: MT7981 (1300MHz)`。
- **提交**：`58d9912`

## 8. OpenWrt One 没有 PMIC，是分立 DC-DC

- **坑**：按 MTK 公版思路去找 PMIC 初始化是走偏了。
- **事实**：OpenWrt One 电源为分立 Buck：LA3484A（U18/U19）、MP8756（UP4/UP6）+ LDO；没有 MT6359 这类 PMIC。
- **提交**：`58d9912`（后续文档也同步说明）

## 9. 1 GiB DRAM 地址回绕探测导致 Data Abort

- **现象**：`FAR 0x80000000` Data Abort，停在内存大小探测。
- **根因**：BL2 往 `0x40000000` 和 `0x40000000 + offset` 写不同图样（`0xa55a5aa5` / `0x5aa5a55a`），offset 从 8MiB 翻倍到 1GiB 访问 `0x80000000`，真实硬件地址线回绕到 `0x40000000`。
- **修复**：在 `0x40000000 + ram_size`（1GiB）映射 RAM alias。
- **验证**：`EMI: complex R/W mem test passed`、`DRAM: 1024MB`。
- **提交**：`58d9912`

## 10. TRNG 未就绪导致 BL31 报错

- **现象**：`ERROR: plat_trng_prng: trng NOT ready`。
- **涉及寄存器**：
  - `0x1020f004` 状态：`DRBG_VALID` 是 bit4
  - `0x1020f030` 随机数输出
- **修复**：状态返回 `0x10`，随机数用 xorshift32 伪随机输出。
- **提交**：`58d9912`

## 11. SNFI 和 SPIM0 是两条 NAND 路径

- **坑**：以为 BootROM 的 SNFI 模型也能给真实 BL2 用。
- **区别**：
  - SNFI/NFI @ `0x11005000`：MTK 专用 SPI-NAND 控制器；当前只实现了 BootROM 的 5 寄存器简化协议
  - SPIM0 @ `0x1100a000`：通用 MTK IPM SPI 主机；真实 OpenWrt One BL2（`mt7981-spim-nand-ubi-ddr4`）和 U-Boot 走这里
- **SPIM0 模型**：14 个寄存器（`CFG0/CFG1/TX_SRC/RX_DST/TX_DATA/RX_DATA/CMD/STATUS0/STATUS1/PAD_SEL/CFG2/TX_SRC_64/RX_DST_64/CFG3_IPM`），DMA 读写内存，解析 `CMD.ACT`、`CFG1` 长度、`CFG3_IPM` 命令/地址字节数。
- **提交**：`58d9912`、`a8c390f`

## 12. BL33/U-Boot 运行在 EL2，必须 `has_el2=true`

- **现象**：BL31 打印 banner 后 `Illegal exception return at EL3`，随后 Prefetch Abort。
- **根因**：BL33 入口 SPSR 是 EL2h，但 CPU 禁用了 EL2，`eret` 到 EL2 非法。
- **修复**：CPU 属性 `has_el2=true`。
- **验证**：U-Boot 正常启动。
- **提交**：`58d9912`

## 13. U-Boot 识别不了 SPI-NAND ID（TF-A / U-Boot 格式不同）

- **现象**：
  ```text
  spi-nand: ... unknown raw ID ...
  ```
- **根因**：
  - TF-A 的 `mtk_spi_nand` 读 4 字节且带 dummy 偏移，期望 `id[1..3] = ef aa 21`
  - U-Boot 的 `drivers/mtd/nand/spi` 读 5 字节，标准格式 `id[0..2] = ef aa 21`（Winbond）
- **修复**：`READ_ID` 按 `rx_len` 兼容两种格式：4 字节返回 `00 ef aa 21`，5 字节返回 `ef aa 21 00 ff`。
- **验证**：
  ```text
  Winbond SPI NAND was found.
  128 MiB, block size: 128 KiB, page size: 2048, OOB size: 64
  ```
- **提交**：`58d9912`

## 14. UBI/FIP 读取与 HW_VER 芯片 ID

- **流程**：BL2 扫描 UBI（从 `0x100000` 起），块 176 找到 `UBI#` EOF marker，找到 `fip` 卷（1046508 字节），加载 FIP 后跳 BL31。
- **HW_VER 坑**：U-Boot 的 CPU 驱动通过 regmap 读 `0x08000000`（`HW_VER_CID`）识别 SoC；未映射时 Data Abort。
- **修复**：`0x08000000` 返回 `0x7981`。
- **验证**：
  ```text
  CPU:   MediaTek MT7981
  Model: OpenWrt One
  ```
- **提交**：`58d9912`

## 15. OpenWrt One 第二路 SPI：SPI2 是 SPI-NOR

- **现象**：U-Boot 启动时对 `0x11009000` 轮询 `STATUS1` 超时 1 秒：
  ```text
  transfer timeout, val: 0xf424a
  ```
- **根因**：OpenWrt One DTS 里 `spi2@11009000` 挂 SPI-NOR（当前没有 NOR 芯片模型）；U-Boot 会探测它。
- **修复**：增加 SPI2 stub，传输立即完成并返回全 `0xff`，U-Boot 很快打印 `unrecognized JEDEC id bytes: ff, ff, ff` 后继续 NAND 启动。
- **提交**：`7634d7d`

## 16. U-Boot 读 UBI 页面用 `0x0b` fast read cache

- **现象**：UBI 扫描全部读到 `0xff`，`no UBI device selected`。
- **根因**：U-Boot 的 SPI-NAND dirmap 用 `SPINAND_PAGE_READ_FROM_CACHE_FAST`（opcode `0x0b`），之前只处理了 `0x03`/`0x6b`。
- **修复**：`0x0b` 按 READ FROM CACHE 处理。
- **提交**：`7634d7d`

## 17. SPI-NAND feature 寄存器：`0xB0` 是配置，`0xC0` 是状态

- **现象**：U-Boot 写 UBI 环境变量全部失败，循环打 `ubi_io_write: error -5` / `erase_worker: failed to erase PEB ...`，把大量 PEB 标坏。
- **根因**：`GET_FEATURE 0xC0`（状态寄存器）错误地返回了配置寄存器值（其中可能带 bit2/bit3 等），U-Boot 当成 `ERASE_FAILED`/`PROG_FAILED`。
- **修复**：
  - `0xB0` → 返回保存的 config
  - `0xC0`（以及其他非配置寄存器）→ 返回 0（ready、无 ECC、无 fail）
  - `SET_FEATURE` 只在 `reg == 0xB0` 时更新 config
- **提交**：`5960ffa`

## 18. U-Boot 写 UBI 需要 NAND 页编程/块擦除和 128MiB 后端

- **现象**：U-Boot 保存 env 失败；PEB 1015 写入超出 32MiB 旧后端。
- **修复**：
  - NAND 后端扩到 128MiB（匹配 W25N01GV 128MB，PEB 128KiB）
  - 实现 `0x84` PROGRAM LOAD RANDOM / `0x02` PROGRAM LOAD：把 TX 数据写入 2112B 页缓存
  - 实现 `0x10` PROGRAM EXECUTE：缓存写回 NAND 页
  - 实现 `0xd8` BLOCK ERASE：擦除 64 页为 `0xff`
- **验证**：`Saving Environment to UBI... done`；U-Boot 读 recovery FIT，校验 kernel/initrd/fdt，`Starting kernel ...`。
- **提交**：`e2b55e3`

## 19. Linux 卡在 BL31：topmisc CPU 上电握手

- **现象**：`Starting kernel ...` 后长时间无输出；PC 停在 `0x43002d90`（EL3），反复轮询 `0x11d1002c`。
- **根因**：Linux 通过 PSCI 拉起 CPU1，BL31 写 topmisc 并等 `0x11d10028 / 0x11d1002c` 的 bit30；返回 0 导致 BL31 永远忙等，内核启动流程无法继续。
- **修复**：`0x11d10028`、`0x11d1002c` 返回 `0x40000000`（bit30 就绪）。
- **验证**：Linux 内核日志出现，继续到 initramfs；`Run /init as init process`、`init: - preinit -`。
- **提交**：`667171b`

## 20. SGMII LynxI PCS ID 为 0 导致 `phylink_add_pcs` Oops

- **现象**：
  ```text
  mtk_soc_eth 15100000.ethernet: unknown PCS device id 00000000
  Unable to handle kernel write to read-only memory at virtual address 000000000000000d
  pc : phylink_add_pcs+0x74/0xa0
  Kernel panic - not syncing: Oops: Fatal exception
  ```
- **根因**：`mtk_soc_eth` 从 `sgmiisys0/1` 读 PCS ID：
  - `0x10060004` / `0x10070004` 应为 `0x4d544950`（`SGMII_LYNXI_DEV_ID`）
  - `0x10060014` / `0x10070014` 高 16 位应为 `0x0001`（version 1）
  - 读到 0 时驱动返回 `ERR_PTR(-ENODEV)`，旧驱动路径未检查 `IS_ERR()`，传给 `phylink_add_pcs` 后解引用触发 Oops
- **修复**：按公开常量返回 PCS ID/version。
- **验证**：不再 panic，启动进入 OpenWrt preinit。
- **提交**：`d4f7b5a`

## 21. crypto_safexcel 探测 EIP197 越界访问 ioremap 窗口

- **现象**：加载 `crypto_safexcel` 时内核 Oops：
  ```text
  Unable to handle kernel paging request at virtual address ffffffc0806dfffc
  FSC = 0x07: level 3 translation fault
  pc : safexcel_irq_ring+0x26c/0x1d80 [crypto_safexcel]
  ```
  （`safexcel_probe_generic` 被内联，符号落在 `safexcel_irq_ring` 范围。）
- **根因**：DT `crypto@10320000` 的 reg 只有 `0x40000`；驱动先按 EIP97 读 `base + 0xfffc` 的 HIA version（期望 `0x35ca`）。通用 pad 返回 0，驱动转入 EIP197 探测，读 `base + 0x90000 + 0xfffc = base + 0x9fffc`，超出 ioremap 窗口，触发内核页表缺页（还没到 QEMU MMIO）。
- **修复**：`0x1032fffc` 返回 `0x35ca`（EIP97 HIA version LE）。驱动走 EIP97 分支，再读 `0x1033fffc` 得到 0，打印 `Probing for EIP97/EIP19x failed - no such device (read 00000000)` 并干净返回 `-ENODEV`，不 panic。
- **验证**：`kmodloader` 继续加载后续模块。
- **提交**：`c6ca660`

## 22. WMAC 未建模时 mt7915 探测超时 + NAPI/任务调度崩溃

- **现象**：`mt798x-wmac 18000000.wifi` 固件超时后 probe 失败，随后 softirq/NAPI 崩溃：
  ```text
  mt798x-wmac 18000000.wifi: Timeout for initializing firmware
  mt798x-wmac 18000000.wifi: probe with driver mt798x-wmac failed with error -5
  Unable to handle kernel paging request at virtual address b146bca0ce3429de
  pc : mt76_dma_attach+0xc8/0x380 [mt76]
  Call trace:
    mt76_dma_attach -> mt76_dma_rx_cleanup -> mt76_dma_tx_cleanup
    -> mt7915_poll_tx -> __napi_poll
  ```
- **根因**：
  1. `mt7915_dma_init()` 已 `napi_enable(&dev->mt76.tx_napi)`。
  2. 固件/MCU 无响应导致 `mt7915_mcu_parse_response()` 超时，排队 `reset_work`（后续会重新 `napi_schedule`）。
  3. 探测失败路径 `mt76_free_device()` 没有清理已 enable 的 NAPI / `reset_work`。
  4. 通用 `soc_pad` 把未建模寄存器写值原样存回；`mt7915_init_hardware()` 往 `INT_SOURCE_CSR (0x18024200)` 写 `~0`，之后 IRQ tasklet 读回 `0xffffffff` 误判有中断并调度 `tx_napi`，访问已释放内存。
- **临时修复**：
  - `MT_TOP_LPCR_HOST_BAND(0/1)` = `0x18060010` / `0x18060020` 恒返回 `0x4`（`FW_OWN_STAT` 置位），让 `mt7915_driver_own()` 在发 MCU 命令前就超时返回 `-EIO`，探测提前失败。
  - `INT_SOURCE_CSR` = `0x18024200`、`INT1_SOURCE_CSR` = `0x18028200` 读 0（写清/读 0 语义），避免写 `~0` 后回读触发假中断。
- **验证**：`kmodloader: done loading kernel modules from /etc/modules.d/*`，无 Oops。
- **提交**：`90d0bd1`、`4e7d704`

## 23. Linux mtk-spi 走中断完成路径，但 SPI IRQ 未接入 GIC

- **现象**：Linux 启动时 SPI-NOR / SPI-NAND 探测全部超时：
  ```text
  mtk-spi 11009000.spi: spi-mem transfer timeout
  spi-nor spi0.0: probe with driver spi-nor failed with error -110
  mtk-spi 1100a000.spi: spi-mem transfer timeout
  spi-nand spi1.0: probe with driver spi-nand failed with error -110
  ```
- **根因**：U-Boot/BL2 轮询 `STATUS1` 判断完成，但 Linux `spi-mt65xx` 的 IPM/spi-mem 路径写完 `CMD.ACT` 后等 `wait_for_completion_timeout(&mdata->spimem_done)`，依赖 SPI 控制器中断完成。模拟器只更新了 `spim_status1`，没有把 SPI 控制器 IRQ 接到 GIC，也没有在传输完成时拉高中断。
- **修复**：
  - 把 SPI0（`0x1100a000`，GIC_SPI 140）和 SPI2（`0x11009000`，GIC_SPI 142）中断线接到 GIC。
  - `CMD.ACT` 完成传输后拉高中断；Linux 中断处理读 `STATUS0`（`0x1c`）或写 `CMD` 时拉低，避免 level-triggered 中断重复触发。
- **验证**：
  ```text
  spi-nor spi0.0: unrecognized JEDEC id bytes: ff ff ff ff ff ff
  spi-nand spi1.0: calibration result: 0x4
  spi-nand spi1.0: Winbond SPI NAND was found.
  spi-nand spi1.0: 128 MiB, block size: 128 KiB, page size: 2048, OOB size: 64
  ubi0: attached mtd1 (name "ubi", size 127 MiB)
  ubi0: good PEBs: 1016, bad PEBs: 0, corrupted PEBs: 0
  ubi0: user volume: 5, internal volumes: 1
  block ubiblock0_4: created from ubi0:4(fit)
  block ubiblock0_4: mapped 1 uImage.FIT filesystem sub-image as /dev/fit0
  ```
  `fitblk` 不再 deferred；后续交互串口已验证进入 `root@(none):~#` shell。
- **提交**：`89bc773`

## 24. CPU1 被 BootROM 停在 wfi，PSCI CPU_ON 不会真正拉起

- **现象**：
  ```text
  CPU1: failed to come online
  CPU1: failed in unknown state : 0x0
  ```
- **根因**：模拟器一开始让双核都从 0x0 跑 BootROM，CPU1 进入 `secondary_park: wfi` 循环，QEMU 认为它已经处于 `PSCI_ON`。Linux 通过 BL31 做 CPU_ON 时，BL31 写：
  - `0x1040003c = MP0_CPUCFG_64BIT (0xf000)`
  - `0x10400040 = secure_entrypoint`
  - `0x11d1002c |= PWR_ON (bit1)`
  - 轮询 `0x11d1002c` 的 `PWR_ACK (bit30)`
  我们只返回了 topmisc bit30，让 BL31 以为上电完成，但没有任何代码把 CPU1 的 PC 改到 BL31 的 secondary entrypoint。
- **修复**：
  - 给 CPU1 设置 QEMU 属性 `start-powered-off=true`，让它复位后处于 `PSCI_OFF` 而不是运行 BootROM。
  - 记录写入 `mp0_misc_config4 (0x10400040)` 的 entry。
  - 拦截 `0x11d1002c` 的 bit1（PWR_ON）写入，调用 QEMU `arm_set_cpu_on(cpu1_mpidr, entry, 0, EL3, AArch64)`，复位并从 BL31 安全入口启动 CPU1。
- **验证**：
  ```text
  smp: Bringing up secondary CPUs ...
  Detected VIPT I-cache on CPU1
  GICv3: CPU1: found redistributor 1 region 0:0x000000000c0a0000
  CPU1: Booted secondary processor 0x0000000001 [0x410fd034]
  smp: Brought up 1 node, 2 CPUs
  SMP: Total of 2 processors activated.
  ```
- **提交**：`5bacc2b`

## 25. xHCI IPPC 时钟稳定位（部分修复）

- **现象**：
  ```text
  xhci-mtk 11200000.usb: clocks are not stable (0x0)
  xhci-mtk 11200000.usb: probe with driver xhci-mtk failed with error -110
  ```
- **根因**：xhci-mtk 读 `mu3c_ippc_regs.ip_pw_sts1`（`ippc` 基址 `0x11203e00`，offset `0x10` → `0x11203e10`），轮询 `STS1_SYSPLL_STABLE | STS1_REF_RST | STS1_SYS125_RST | STS1_XHCI_RST = 0xd01`（另有 U3_MAC_RST bit16）；通用 pad 返回 0 导致超时。
- **修复（部分）**：`0x11203e10` 返回 `0x1d01`。现在 clocks 检查通过并注册 USB bus，但 xHCI 主寄存器块 `0x11200000` 仍未建模，后续卡在：
  ```text
  xhci-mtk 11200000.usb: Host halt failed, -110
  ```
  需要补 xHCI host capability/operational 寄存器（至少 HCRST/USBSTS）才能让 xHCI 初始化完成。
- **提交**：`db75aef`

## 26. xHCI host 寄存器最小模型

- **现象**：补了 IPPC 时钟位后，USB bus 已注册，但卡在：
  ```text
  xhci-mtk 11200000.usb: Host halt failed, -110
  ```
- **根因**：xHCI capability/operational 寄存器块 `0x11200000` 未建模，Linux `xhci_hcd` 读 HCS 参数、扩展 capability（xECP/USB2 protocol port）、USBCMD/USBSTS、PAGE_SIZE、RTSOFF/DBOFF 等都是 0。
- **修复**：在 `0x11200000`（size `0x2e00`）加最小模型：
  - CAPLENGTH `0x40`，xHCI version `0x100`
  - HCSPARAMS1：32 slots / 1 interrupter / 1 USB2 port
  - HCCPARAMS：xECP = `0x20`
  - 扩展能力：USB 2.0 protocol cap，offset `0x20`，1 个 port
  - DBOFF `0x2000`、RTSOFF `0x1000`、PAGE_SIZE `4K`
  - USBCMD 写 `CMD_RESET` 自清并保持 HCH halted；读写 `CMD_RUN` 同步更新 USBSTS.HCH
  - 其余 CRCR/DCBAAP/CONFIG/runtime/doorbell 作为普通读写存储
- **验证**：
  ```text
  xhci-mtk 11200000.usb: xHCI Host Controller
  xhci-mtk 11200000.usb: new USB bus registered, assigned bus number 1
  xhci-mtk 11200000.usb: hcc params 0x00080000 hci version 0x100 quirks ...
  xhci-mtk 11200000.usb: irq 82, io mem 0x11200000
  hub 1-0:1.0: USB hub found
  ```
  实际 USB 设备传输（TRB/event ring）仍未建模。
- **提交**：`0f36988`

## 27. SPI2 NOR 缺失导致 ethernet defer（NVMEM MAC 读不到）

- **现象**：
  ```text
  platform 15100000.ethernet: deferred probe pending: (reason unknown)
  ```
- **根因**：`mac@0` 的 MAC 来自 SPI-NOR `factory` 分区的 NVMEM `macaddr@24`；SPI2 只是返回全 `0xff`，Linux spi-nor 探测不到 JEDEC ID，不创建 MTD/NVMEM provider，`of_get_ethdev_address()` 永远 `-EPROBE_DEFER`。
- **修复**：
  - 在 SPI2 (`0x11009000`) 实现最小 Winbond W25Q128JV（16MiB）SPI NOR：DMA TX/RX、READ ID `0x9f` -> `ef 40 18`、RDSR、READ `0x03/0x0b`，SFDP/其他命令返回 `0xff`
  - backing array 写入 `factory` 分区 MAC：`0x40024`（macaddr@24）和 `0x40004`（macaddr@4）
  - 验证 Linux 生成 4 个 MTD 分区：`bl2-nor` / `factory` / `fip-nor` / `recovery`
- **提交**：`2eff0e8`

## 28. MTK PHY IAC MDIO 访问未建模导致 mdio timeout

- **现象**：
  ```text
  mtk_soc_eth 15100000.ethernet: mdio: MDIO timeout
  mtk_soc_eth 15100000.ethernet: probe with driver mtk_soc_eth failed with error -5
  ```
- **根因**：`mtk_mdio_read/write` 写 `PHY_IAC @ 0x15110004`（`PHY_IAC_ACCESS | START | CMD | REG | ADDR | DATA`），然后轮询 bit31 `ACCESS` 清零。通用 soc pad 把写入值存起来继续返回，bit31 永远为 1。
- **修复**：实现最小 IAC C22/C45 事务模型：
  - `PHY_IAC_OUT 0x15110004` 写入带 ACCESS 时立即执行 C22/C45 读写，清除 bit31，读数据放低 16 位
  - 维护每 PHY 16-bit 寄存器表；预置内部 MT7981 PHY ID `0x03a29461`（addr 0）和 Airoha EN8811H ID `0x03a2a411`（addr 15），以及 BMSR/1000BASE-T 位
- **结果**：两个 PHY 都被 MDIO 探测到；`mtk_soc_eth` 探测成功并注册 `eth0`/`eth1`；OpenWrt 把 `eth1` 挂到 `br-lan`。外部 EN8811H 固件/MCU 和实际 DMA 收发仍未建模，内部 PHY 因 efuse 数据无效回退 Generic PHY。
- **提交**：`ee516b1`

## 29. PCIe link down：补齐 LINKUP / LTSSM 状态

- **现象**：
  ```text
  mtk-pcie-gen3 11280000.pcie: PCIe link down, current LTSSM state: detect.quiet (0x0)
  mtk-pcie-gen3 11280000.pcie: probe with driver mtk-pcie-gen3 failed with error -110
  ```
- **根因**：`mtk-pcie-gen3` 轮询 `PCIE_LINK_STATUS_REG (base+0x154)` bit8 `PCIE_PORT_LINKUP`；通用 pad 返回 0。
- **修复**：`0x11280154` 返回 `0x100`（PORT_LINKUP），`0x11280150` 返回 `0x14 << 24`（LTSSM L2_IDLE）。Linux 完成 host bridge 探测并注册 `0000:00`；无实际端点设备/ECAM 模型。
- **提交**：`0cb4f9f`

## 30. MT7981 内部 PHY efuse 校准数据为 0

- **现象**：
  ```text
  MediaTek MT7981 PHY mdio-bus:00: invalid efuse data
  MediaTek MT7981 PHY mdio-bus:00: probe with driver MediaTek MT7981 PHY failed with error -22
  ```
- **根因**：`mtk-ge-soc` 的 `mt7981_phy_probe` 从 `efuse@11f20000` 的 `phy-calib@8dc`（4 个 u32）读校准数据，通用 pad 返回全 0，触发 `invalid efuse data`。
- **修复**：`0x11f208dc..0x11f208eb` 的 4 个 word 返回 `0x01010101`，`0x11f20274..0x11f2027f` 热校准也返回非零。
- **验证**：
  ```text
  MediaTek MT7981 PHY mdio-bus:00: TX-VCM SW cal result at low margin 0x0
  mtk_soc_eth 15100000.ethernet eth1: PHY [mdio-bus:00] driver [MediaTek MT7981 PHY] (irq=POLL)
  ```
  外部 Airoha EN8811H 仍因固件/MCU 未建模而 probe 失败，eth0 打开时 2500base-x validation 失败；eth1/br-lan 使用内部 PHY 正常注册。
- **提交**：`4fc8653`

## 31. PHY C22 间接 MMD 与 EN8811H/PMA 能力寄存器

- **现象**：
  - 内部 MT7981 PHY 探测报 `cal_cycle failed: -110`，回退 Generic PHY。
  - 外部 EN8811H 探测报 `en8811h_wait_mcu_ready failed: -110` / `Load firmware failed: -19`；随后 `eth0` 打开报 `validation of 2500base-x ... failed: -EINVAL`。
- **根因**：两个 PHY 驱动都通过 C22 间接 MMD（MII 寄存器 13/14）访问厂商寄存器：
  - PHY 内核校准轮询 `VEND1 0x17b` 的 cal clock，并读 `0x17a` 完成位。
  - EN8811H 等待 `VEND1 0x8009 == 2`（FW READY），并通过 PMA/AN MMD 的 `1.8 STAT2`、`1.11 EXTABle`、`1.21 NG_EXTABle`、`1.1`、`7.1` 读取 2.5GBASE-T 能力。
  - 之前只建模了普通 C22 寄存器，间接 MMD 读返回上次写入的寄存器号/0，导致校准超时、FW 状态不 ready、PHY 能力为空。
- **修复**：
  - 按 PHY 跟踪 `MMD_CTRL/DEVAD/register`，支持 C22 间接 MMD 读写。
  - 返回内部 PHY 校准位、EN8811H FW READY 和 PMA 2.5GBASE-T 能力位。
  - 预置 BMCR/BMSR/LPA/1000BASE-T 等基本 MII 寄存器。
- **验证**：
  ```text
  eth0: PHY [mdio-bus:0f] driver [Airoha EN8811H] (irq=53)
  eth0: configuring for phy/2500base-x link mode
  eth1: PHY [mdio-bus:00] driver [MediaTek MT7981 PHY] (irq=POLL)
  eth1: configuring for phy/gmii link mode
  ```
  不再出现 `validation failed` / `cal_cycle failed` / `Load firmware failed`。实际 MAC DMA 收发仍未实现。
- **提交**：`d657beb`

## 32. crypto_safexcel EIP97 探测寄存器

- **现象**：仅返回 EIP97 HIA version 后，驱动仍打印 `Probing for EIP97/EIP19x failed - no such device`。
- **根因**：后续 EIP97 版本、PE 版本、HIA options、ring AIC 版本和 DSE thread 状态都读到 0，探测/初始化失败或 DSE 等待死循环。
- **修复**：
  - `0x1033fffc = 0x9e61`（EIP97 version）
  - `0x10331ffc = 0x31ce`（EIP206 PE version）
  - `0x103313fc = 0x9f60`（EIP96 version）
  - `0x1032fff8 = 0x04000001`（HIA options: hwdataw=2, 1 ring）
  - `0x1032e01c = 0x36c9`（EIP201 ring AIC version）
  - `0x1032f604 = 0xf000`（DSE thread complete）
- **验证**：
  ```text
  crypto-safexcel 10320000.crypto: EIP97:0(0,1,1,1)-HIA:0(2,0,0),PE:0/0(alg:00000000)/0/0/0
  ```
  模块探测成功，kmodloader 继续；描述符/数据面请求仍未真正执行。
- **提交**：`8b1c8fa`

## 33. PCIe 配置空间无 endpoint 的读值

- **现象**：host bridge 探测成功，但配置空间窗口 `0x11281000-0x11281fff` 落到通用 pad 返回 0；按 PCIe 语义无设备应返回 `0xffffffff`。
- **修复**：该窗口读返回 `0xffffffffu`；写仍由通用 pad 忽略/记录。
- **提交**：`f1895d9`

## 34. WMAC/mt7915 模拟：MCU ring、固件状态机、EEPROM 与中断门控

- **现象**：早期只让 LPCR `FW_OWN_STAT` 恒置位，驱动以 `Timeout for driver own / probe failed -5` 提前失败；真正放开后第一条 MCU 命令 `Message 00000010 (seq 1) timeout`，WiFi probe `-11`。
- **根因/关键点**：
  - WMAC 中断线是电平中断。handler 写 `INT_MASK_CSR=0` 后如果 IRQ 线仍保持高电平，GIC 会在 `gic_handle_irq` 里死循环重复进入 handler，tasklet 永远没机会运行；因此需要建模 `IRQ line = (INT_SOURCE_PENDING & INT_MASK) != 0`，handler 写 mask 0 时拉低中断线，tasklet 再读/清 `INT_SOURCE_CSR`。
  - MCU ring：MT7981 使用 WFDMA0 ring（ring base `0x24300`，idx 按 `q_id` 排列）；WM/WA/FWDL 的 `cpu_idx` 写入触发处理，RXQ_MCU ring base `0x24500` 用于写 MCU 响应事件。
  - MCU 命令格式：`mt76_connac2_mcu_txd`，`seq` 在 offset 39，`pq_id=0x8000` 表示普通命令；`PATCH_SEM_CONTROL` 结果字节在 RX event offset 32（release=3、get=2）；`FW_START_REQ (cid 0x02)` 把 `MT_TOP_MISC` 状态切到 `FW_STATE_RDY=7`。
  - `MT_TOP_LPCR_HOST_BAND` 返回 0 让 `driver_own` 通过；`MT_TOP_MISC` 初始 `FW_STATE_FW_DOWNLOAD=1`，固件 start 后切 `7`。
  - 驱动需要 SPI-NOR factory 分区的有效 EEPROM（`0x7981` chip id、MAC、2G/5G band 选择、stream 数、基础 TX power）；否则走 backup firmware 失败。
- **验证**：
  ```text
  mt798x-wmac 18000000.wifi: HW/SW Version: 0x8a108a10, Build Time: 20260515121445a
  mt798x-wmac 18000000.wifi: WM Firmware Version: ____000000, Build Time: 20260515121504
  mt798x-wmac 18000000.wifi: WA Firmware Version: DEV_000000, Build Time: 20260515121859
  mt798x-wmac 18000000.wifi: registering led 'mt76-phy0'
  mt798x-wmac 18000000.wifi: registering led 'mt76-phy1'
  ```
  WiFi 探测成功并注册两个 wiphy（phy0/phy1），不再出现 MCU timeout / probe failed。
- **说明**：这里模拟的是固件下载/命令响应/EEPROM/wiphy 注册路径；真实 RF/空口帧收发仍未模拟。

## 35. Linux MT7981 I2C 控制器走 DMA 窗口 + PCF8563 RTC 探测

- **现象**：
  ```text
  rtc-pcf8563 0-0051: pcf8563_probe: write error
  rtc-pcf8563 0-0051: probe with driver rtc-pcf8563 failed with error -110
  ```
- **根因**：DTS 的 `i2c@11007000` 有两个窗口：主寄存器 `0x11007000` 和 DMA 控制窗口 `0x10217080`。Linux `i2c-mt65xx` 把 TX/RX 缓冲物理地址、长度写入 DMA 窗口并置 `DMA+0x08` 启动，然后等待 GIC SPI 136 的中断完成；通用 pad 既不搬数据也不拉 IRQ，`regmap_update_bits(0x0e)` 的 write+read 传输超时。
- **修复**：
  - 新增 `hw/arm/mt7981-i2c.c`（`mt7981-i2c` QOM 设备）：主窗口保存寄存器/中断状态，DMA 窗口在 start 时按 TX/RX 地址长度访问 guest RAM，通过 QEMU I2C bus 执行 write/read/repeated-start 传输，完成后置状态 bit0 并拉高 SPI 136 IRQ。
  - 新增 `hw/arm/rtc-pcf8563.c`（`pcf8563` I2C slave）：16 字节寄存器（控制、BCD 时间、告警/CLKOUT/TIMER），按 PCF8563 协议先写寄存器指针再连续读写。
  - 机器初始化 `i2c@11007000` + `0x10217080`，在 I2C bus 地址 `0x51` 挂 `pcf8563`；同时补齐 eFuse `0x11f208c8/0x11f208c9` 的 USB3 阻抗/中断校准值，去掉 T-PHY 的 `no u3 intr efuse` 告警。
- **验证**：
  ```text
  rtc-pcf8563 0-0051: registered as rtc0
  rtc-pcf8563 0-0051: setting system clock to 2026-12-26T... UTC
  ```
  `/sys/class/rtc/rtc0/date` 与 `time` 可读；OpenWrt 全部模块加载后无 `probe ... failed`。

---

## 仍待解决的坑（当前状态）

1. **外设未建模（Wi-Fi 按需求不做）**
   - WMAC/mt7915：已模拟 MCU ring/固件响应/EEPROM，探测成功并注册 phy0/phy1；真实 RF/空口帧收发未模拟
   - PCIe：host bridge 已探测；配置空间无 endpoint（返回 0xffffffff），无真实设备
   - USB xHCI：改用 QEMU 标准 sysbus-xHCI core + MT7981 IPPC 寄存器桩；1 个 USB2 root port，可挂载标准 USB 设备（USB3 端口按 OpenWrt One DTS 禁用）
   - 以太网：QDMA/PDMA 数据面已实现（SLIRP WAN/LAN 可用）；仅保留基础 PHY/MDIO 模拟边界
   - SPI NOR：最小 W25Q128 模型，支持 WREN/PP/SE/BE 写擦除（内存态，不持久化到主机文件）
   - SPI-NAND：页编程/块擦除会写回 `-drive` 指定的 raw 镜像；仍无真实 BCH ECC/坏块管理
   - crypto_safexcel：EIP97 探测成功并注册算法；描述符 ring/数据面未执行

2. **工程/发布流程坑**

---

## 复现/回归命令

```sh
# 编译
cd build11 && ninja -j2 qemu-system-aarch64

# 真实 BL2 -> U-Boot -> Linux preinit
timeout 35 ./build11/qemu-system-aarch64 -M openwrt-one -nographic \
  -bios openwrt-one/out/bootrom.bin \
  -drive if=none,id=nand,format=raw,file=/tmp/opencode/nand-full.bin
```

> `nand-full.bin` 由官方 `openwrt-...-snand-factory.bin` 按 2KiB data + 64B OOB、2112B 步进打包，OOB[8..11] 写 CRC32。

---

## 相关文档

- 寄存器与位域：`openwrt-one/docs/registers.md`
- 项目 README：`openwrt-one/README.md`
