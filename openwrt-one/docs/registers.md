# OpenWrt One / MT7981 模拟器寄存器手册

面向 `qemu-system-aarch64 -M openwrt-one` 的公开寄存器说明，重点记录 SPI-NAND 相关的两块控制器：

- **NFI（NAND Flash Interface）**：`0x11005000`，大小 `0x500`（`mt7981-nfi` 设备：DMA/页缓存/中断/ECC）
- **SNFI/SNF（Serial NAND MAC）**：`0x11005500`，大小 `0x400`（`mt7981-snf` 设备：MAC/GPRAM/NAND 芯片命令）
- **SPIM0**：`0x1100a000`（MTK IPM SPI 主机控制器，真实 BL2 读 SPI-NAND/UBI/FIP 走这里，参考驱动共 14 个寄存器）

> 注意：`0x11005000` 在真实 MT7981 上是 NFI/SNFI 控制器（地址来自 TF-A `reg_base.h` 的 `NFI_BASE`）。QEMU 里拆成 `mt7981-nfi`（`0x11005000..0x110054ff`）和 `mt7981-snf`（`0x11005500..0x110058ff`）两个 SysBusDevice，通过 API 连接；真实 OpenWrt One BL2 的固件配置是 `mt7981-spim-nand-ubi-ddr4`，SPI-NAND 走 `SPI0_BASE = 0x1100a000` 的 SPI 主机路径。

---

## 0. 缩写说明

| 缩写 | 全称 | 含义 |
| --- | --- | --- |
| **SNFI** | **Serial NAND Flash Interface** | 串行 NAND 闪存接口，MediaTek 对 SPI-NAND 控制器的叫法 |
| **NFI** | NAND Flash Interface | NAND 闪存接口；MT7981 的 `NFI_BASE` 也是 `0x11005000` |
| **SPIM / SPI** | Serial Peripheral Interface Master | 通用 SPI 主机控制器；MT7981 的 `SPI0_BASE` / SPIM0 在 `0x1100a000` |
| **SPI-NAND** | SPI NAND Flash | 走 SPI 接口的 NAND 闪存 |
| **OOB** | Out-Of-Band | 每页数据区的额外备用区（本模型为 64 B，存坏块标记/ECC） |
| **ECC** | Error Correction Code | 纠错码；当前模型用 CRC32 简化模拟 |
| **DMA** | Direct Memory Access | 直接内存访问，SPIM0 通过 `TX_SRC`/`RX_DST` 地址读写内存 |
| **UBI** | Unsorted Block Images | NAND 上的逻辑卷管理层，OpenWrt One 的 FIP 在 UBI `fip` 卷里 |
| **FIP** | Firmware Image Package | TF-A 固件包（BL31、BL33/U-Boot 等） |
| **BL2 / BL31 / BL33** | Boot Loader stage 2 / 3-1 / 3-3 | TF-A 引导阶段：BL2 初始化 DDR 并加载 FIP，BL31 运行时固件，BL33 通常是 U-Boot |

---

## 1. 地址总览

| 模块 | 基址 | 大小 | 说明 |
| --- | --- | --- | --- |
| BootROM | `0x00000000` | 64 KiB | `-bios bootrom.bin`，`memory_region_init_rom` 只读 ROM |
| INTER_SRAM | `0x00100000` | 256 KiB | BootROM 读 NAND 页的临时 SRAM，也是教学 BL2 加载地址 |
| L2 SRAM | `0x00200000` | 512 KiB | 真实 BL2 链接基址 `0x00201000` |
| RAM | `0x40000000` | 1 GiB（默认） | 另在 `0x40000000 + ram_size` 处映射同大小 alias，模拟 1 GiB DRAM 地址回绕探测 |
| GICv3 | GICD `0x0c000000` / GICR `0x0c080000` | — | — |
| UART0 | `0x11002000` | 4 KiB | `ns16550a`，IRQ 123，`regshift=2` |
| **NFI** | **`0x11005000`** | `0x500` | NAND DMA/页缓存/中断/ECC 核心 |
| **SNF** | **`0x11005500`** | `0x400` | Serial NAND MAC/GPRAM 与 NAND 命令 |
| **SPIM0（真实路径）** | **`0x1100a000`** | 4 KiB | 真实 BL2 的 MTK IPM SPI 主机，14 个寄存器（QEMU 实现子集） |
| SoC fallback pad | `0x10000000` | `0x10000000` | 优先级最低（-2），未建模外设返回存储值/0，`-d unimp` 可打日志 |

---

## 2. NFI/SNFI 控制器（`0x11005000`）

当前按 MTK `mtk-snand` 驱动的 NFI 寄存器模型实现（保留 BootROM 使用的 raw 2K+64B 路径；完整 ECC/FDM 自动格式仍简化）。寄存器块偏移如下：

| 偏移 | 名称 | 说明 |
| --- | --- | --- |
| `0x000` | `NFI_CNFG` | OP_MODE/ECC/DMA 模式；DMA_MODE bit0、READ_MODE bit1、DMA_BURST bit2、OP_MODE bits12..14 |
| `0x004` | `NFI_PAGEFMT` | 页/FDM 格式（存储） |
| `0x008` | `NFI_CON` | bit0 `FIFO_FLUSH`、bit1 `NFI_RST`、bit8 `CON_BRD`、bit9 `CON_BWR`、bits12..16 sector 数 |
| `0x010` | `NFI_INTR_EN` | bit31 `INTR_EN`、bit8 `CUS_READ`、bit7 `CUS_PG` |
| `0x014` | `NFI_INTR_STA` | 中断状态（写 1 清） |
| `0x020` | `NFI_CMD` | `DUMMY_READ(0)` / `DUMMY_WRITE(0x80)` |
| `0x040` | `NFI_STRDATA` | bit0 `STR_DATA` 启动 DMA |
| `0x060` | `NFI_STA` | FSM 状态（模型恒 idle） |
| `0x064` | `NFI_FIFOSTA` | FIFO 余量（模型恒 0） |
| `0x070` | `NFI_ADDRCNTR` | 写完成后的 sector 计数（写 DMA 完成置 `sectors << 12`） |
| `0x080` | `NFI_STRADDR` | DMA 目标/源 guest 物理地址（32 位） |
| `0x084` | `NFI_BYTELEN` | 读完成后的 sector 计数（读 DMA 完成置 `sectors << 12`） |
| `0x0a0` | `NFI_FDM0L` | FDM 寄存器（存储） |
| `0x220` | `NFI_DEBUG_CON1` | 存储 |
| `0x224` | `NFI_MASTERSTA` | DMA 进行中返回 bit0 BUS_BUSY，否则 0 |
| `0x500` | `SNF_MAC_CTL` | bit3 `SF_MAC_EN`、bit2 `SF_TRIG`、bit1 `WIP_READY`、bit0 `WIP` |
| `0x504` | `SNF_MAC_OUTL` | MAC 输出字节数 |
| `0x508` | `SNF_MAC_INL` | MAC 输入字节数 |
| `0x510` | `SNF_RD_CTL2` | 读 cache 命令/dummy 配置（存储） |
| `0x514` | `SNF_RD_CTL3` | 读 cache 列地址（存储） |
| `0x524` | `SNF_PG_CTL1` | page load 命令配置（存储） |
| `0x528` | `SNF_PG_CTL2` | page load 列地址（存储） |
| `0x538` | `SNF_MISC_CTL` | bit28 `SW_RST`、自定义读写使能等 |
| `0x53c` | `SNF_MISC_CTL2` | 读写字节数（存储） |
| `0x548` | `SNF_DLY_CTL3` | 采样延迟（存储） |
| `0x550` | `SNF_STA_CTL1` | bit28 `CUS_PG_DONE`、bit27 `CUS_READ_DONE`、bit29 模型 ECC/DMA 错误；写对应位清状态 |
| `0x55c` | `SNF_CFG` | 存储 |
| `0x800..0x89f` | `SNF_GPRAM` | MAC 命令/响应共享缓冲（0xa0 字节） |

### 执行流程

1. **MAC 命令**：驱动把 opcode 写入 `SNF_GPRAM`，设置 `SNF_MAC_OUTL/INL`，写 `SNF_MAC_CTL = SF_MAC_EN | SF_TRIG`。
   - 模型解析 GPRAM 命令：`READ_TO_CACHE (0x13)` 设当前页；`PROGRAM_EXECUTE (0x10)` 把页缓存写回 NAND；`BLOCK_ERASE (0xd8)` 擦块；`WRITE_ENABLE/RESET/GET_FEATURE/SET_FEATURE/READ_ID` 更新状态或在 GPRAM 返回响应。
   - 完成后 `SNF_MAC_CTL` 返回 `SF_MAC_EN | WIP_READY`，`WIP=0`。
2. **NFI DMA 读**：写 `NFI_CNFG` 为 `OP_MODE_CUST | DMA_BURST | READ_MODE | DMA_MODE`、`NFI_STRADDR` 指向 guest 页缓存、`NFI_CON` 置 `CON_BRD`，写 `NFI_STRDATA.STR_DATA`。
   - 控制器从当前 NAND 页把 raw `2048 + 64B` 页数据通过 `Mt7981DmaChannel` 写入 guest 内存；`QEMUTimer` 异步完成。
   - 校验 OOB[8..11] CRC32 与 2048B 数据，失败置 `SNF_STA_CTL1` bit29；完成置 `CUS_READ_DONE`、`NFI_BYTELEN = sectors << 12`、`NFI_INTR_STA.CUS_READ` 并拉高 GIC SPI 121。
3. **NFI DMA 写**：`NFI_CNFG` 为 `OP_MODE_PROGRAM | DMA_BURST | DMA_MODE`、`NFI_CON` 置 `CON_BWR`，写 `NFI_STRDATA`；DMA 从 `NFI_STRADDR` 读入 2112B 到页缓存，完成后置 `CUS_PG_DONE`、`NFI_ADDRCNTR = sectors << 12`；随后 MAC `PROGRAM_EXECUTE` 写回 NAND。

说明：

- NFI/SNF 拆成两个设备：`mt7981-nfi` 持有 DMA 通道/页缓存/IRQ(121)，`mt7981-snf` 持有 MAC 寄存器/GPRAM/NAND 命令；DMA 仍属于 NFI 控制器自身，不是 SoC 公共 DMA。
- 当前 ECC 用 OOB[8..11] CRC32 简化（不是真实 BCH），`SECT`/`FDM` 自动格式和真实 ECC 引擎寄存器尚未实现；DMA 固定按 raw 2112B 页传输。
- `bootrom.S` / `bootrom_verify.c` 均走 `SNF_MAC READ_TO_CACHE` + NFI custom DMA 读路径，读入 SRAM scratch 后检查 OOB[0] 坏块和 ECC 错误。

### NAND 后端布局（简化）

- 页大小：2048 B；OOB：64 B；步进：`2048 + 64 = 2112 B`
- 每块：64 页 = 128 KiB
- 后端当前大小：128 MiB（内存 buffer）
- `OOB[0]`：坏块标记，`0xFF` 为好块
- `OOB[8..11]`：小端 CRC32(data)，用于模拟 ECC 校验
- 真实 BL2 的 SPIM 路径从同一 NAND 布局读取：页数据 + OOB

---

## 3. SPIM0（SPI Master 0）/ MTK IPM SPI 主机（`0x1100a000`）

**驱动侧寄存器数：14 个**，定义来自 TF-A `mtk_spi.c`：

| 偏移 | 绝对地址 | 名称 | 访问 | QEMU 模型 | 说明 |
| --- | --- | --- | --- | --- | --- |
| `0x00` | `0x1100a000` | `CFG0` | R/W | 存储 | SCK high/low、CS hold/setup 时序 |
| `0x04` | `0x1100a004` | `CFG1` | R/W | 存储并用于长度 | CS idle、packet loop、packet length |
| `0x08` | `0x1100a008` | `TX_SRC` | R/W | 使用 | DMA 发送缓冲区物理地址（32 位） |
| `0x0c` | `0x1100a00c` | `RX_DST` | R/W | 使用 | DMA 接收缓冲区物理地址（32 位） |
| `0x10` | `0x1100a010` | `TX_DATA` | W | 未实现 FIFO | FIFO 写数据口 |
| `0x14` | `0x1100a014` | `RX_DATA` | R | 未实现 FIFO | FIFO 读数据口 |
| `0x18` | `0x1100a018` | `CMD` | R/W | 触发传输 | bit0 `ACT` 写 1 启动一次传输；bit2 `RST` 复位 |
| `0x1c` | `0x1100a01c` | `STATUS0` | R | 返回 0 | 状态 0 |
| `0x20` | `0x1100a020` | `STATUS1` | R | bit0 置 1 | 传输完成标志；`mtk_spi_wait_for_transfer_done` 轮询 bit0 |
| `0x24` | `0x1100a024` | `PAD_SEL` | R/W | 存储 | 引脚选择 |
| `0x28` | `0x1100a028` | `CFG2` | R/W | 存储 | SCK high/low（增强时序） |
| `0x2c` | `0x1100a02c` | `TX_SRC_64` | R/W | 仅存储 | 64 位 DMA 地址高/扩展寄存器 |
| `0x30` | `0x1100a030` | `RX_DST_64` | R/W | 仅存储 | 64 位 DMA 地址高/扩展寄存器 |
| `0x40` | `0x1100a040` | `CFG3_IPM` | R/W | 解析字段 | IPM 命令/地址长度、方向、NODATA 等 |

### 关键位域

`CMD`（`0x18`）：

| 位 | 名称 | 说明 |
| --- | --- | --- |
| 0 | `ACT` | 启动传输；QEMU 在写入时立即执行一次 SPI-NAND 事务并自清该位 |
| 2 | `RST` | 软件复位，清 `STATUS1` |
| 10 | `RX_DMA` | 接收 DMA 使能 |
| 11 | `TX_DMA` | 发送 DMA 使能 |

`CFG1`（`0x04`）：

| 位 | 字段 | 说明 |
| --- | --- | --- |
| 8..15 | `PACKET_LOOP` | 循环次数 - 1 |
| 16..31 | `IPM_PACKET_LENGTH` | 每包字节数 - 1；数据长度 = `(field+1) * (loop+1)` |

`CFG3_IPM`（`0x40`）：

| 位 | 字段 | 说明 |
| --- | --- | --- |
| 5 | `NODATA_FLAG` | 无数据阶段；此时忽略 CFG1 长度 |
| 8..11 | `CMD_BYTELEN` | 命令字节数，通常为 1 |
| 12..15 | `ADDR_BYTELEN` | 地址 + dummy 字节数 |

`STATUS1`（`0x20`）：

| 位 | 名称 | 说明 |
| --- | --- | --- |
| 0 | 完成 | 传输完成后置 1，驱动轮询它后继续 |
| 1 | 错误 | TX/RX DMA 访问 guest 内存失败或使用 `TX_SRC` 但未置 `TX_DMA` 时置 1 |

### QEMU 如何执行一次 SPIM 传输

1. 驱动把 `opcode + 地址(+dummy) + 可选 TX 数据` 放到 `TX_SRC` 指向的 RAM；
2. 写 `CFG1/CFG3_IPM/TX_SRC/RX_DST`；
3. 写 `CMD`：先设 `TX_DMA`（读方向再加 `RX_DMA`），最后置 `ACT`；
4. QEMU 启动显式 `Mt7981DmaChannel`：从 `TX_SRC` 做 guest→设备 DMA 读入发送缓冲区；
5. 解析命令和地址，访问 NAND/NOR 模型；读方向启动 `RX_DST` 做设备→guest DMA 写回；
6. 传输通过 `QEMUTimer` 异步完成：成功置 `STATUS1.bit0=1`，DMA 失败/未置 `TX_DMA` 置 `STATUS1.bit1=1`，并拉高/拉低对应 IRQ。

> FIFO 模式（`TX_DATA/RX_DATA`）当前未实现；真实 BL2 与 U-Boot 走的是 DMA 路径。

---

## 4. 模拟器支持的 SPI-NAND 命令

SPIM0 模型当前处理以下命令（`opcode` 为 `TX_SRC` 缓冲区首字节）：

| Opcode | 命令 | 地址字节 | 说明 |
| --- | --- | --- | --- |
| `0x06` | WRITE ENABLE | 0 | 空操作 |
| `0x0F` | GET FEATURE | 1 | 读 STATUS（`0xA0` 返回 0）或 CFG |
| `0x1F` | SET FEATURE | 1 | 保存 CFG |
| `0x9F` | READ ID | 0 | 返回 `00 EF AA 21`（匹配驱动里的 `W25N01GV` 表项） |
| `0x13` | PAGE READ / LOAD PAGE | 3（大端页号） | 把 NAND 页 + OOB 读入内部 2112 B 缓存 |
| `0x03` | READ FROM CACHE | 2（+1 dummy） | 从缓存 `column` 位置读数据 |
| `0x6B` | READ FROM CACHE 4x | 2（+1 dummy） | 模型按同一读缓存路径处理（忽略线宽差异） |
| `0x02` | PROGRAM LOAD | 2 | 空操作（写路径未实现） |
| `0x10` | PROGRAM EXECUTE | 0 | 空操作 |
| `0xD8` | BLOCK ERASE | 3 | 空操作 |
| `0xFF` | RESET | 0 | 空操作 |

---

## 5. 其他已建模的简化寄存器（当前 machine）

这些寄存器在 `soc_pad_lookup()` 里做最小返回，用来让真实 BL2/BL31 越过初始化检查：

| 地址 | 用途 | 当前返回值 / 行为 |
| --- | --- | --- |
| `0x1001b320` | CPU 频率计 | 根据 `0x1001b324` 写入的 valid 值返回 `(valid << 16) | 0x1000` |
| `0x1001b324` | 频率计配置 | 普通存储，供上面读取 |
| `0x1020f004` | TRNG 状态 | `0x10`（`DRBG_VALID`） |
| `0x1020f030` | TRNG 随机数 | xorshift32 伪随机序列 |
| `0x10234050` | DRAMC RTSWCMD 完成 | `1`（bit0） |
| `0x102340c8` | DRAMC 状态 | `1` |
| `0x10234120` | DRAMC engine2 状态 | `0x13`（engine done + compare pass） |
| `0x10234124` | DRAMC engine2 数据 lane 结果 | `0xFF`（全 lane pass） |
| `0x10234080` | DRAMC RWOFOEN 队列 | `4`（bit2 完成） |
| `0x10234170` | DRAMC 等待状态 | `8` |
| `0x10238500` | DQS gating 窗口状态 | `0x2323` |
| `0x11d10028` / `0x11d1002c` | topmisc CPU power-on 握手 | `0x40000000`（bit30 就绪） |
| `0x10060004` / `0x10070004` | SGMII LynxI PCS device ID | `0x4d544950` |
| `0x10060014` / `0x10070014` | SGMII PCS version | `0x00010000`（version 1） |
| `0x1032fffc` | safexcel EIP97 HIA version | `0x35ca`（避免走 EIP197 越界探测） |
| `0x18060010` / `0x18060020` | WMAC LPCR host band0/1 | `0x4`（`FW_OWN_STAT` 置位，探测提前失败） |
| `0x18024200` / `0x18028200` | WMAC INT/INT1 source | `0`（写清/读 0） |
| GIC SPI 140 | SPI0 (`0x1100a000`) IRQ | 传输完成拉高，读 STATUS0/写 CMD 拉低 |
| GIC SPI 142 | SPI2 (`0x11009000`) IRQ | 同上 |
| `0x1040003c` | MCUCFG MP0_MISC_CONFIG3 | BL31 写 `0xf000`（64-bit CPUCFG） |
| `0x10400040` | MCUCFG MP0_MISC_CONFIG4 | CPU1 secure entrypoint |
| `0x11d1002c` | TOP_MISC CPU1 PWR_CON | 写 bit1 上电，轮询 bit30 ack；拦截上电调用 `arm_set_cpu_on` |
| `0x11203e10` | xHCI IPPC IP_PW_STS1 | `0x1d01`（PLL stable + resets inactive） |
| `0x15110004` | MTK PHY IAC MDIO | 写发起 C22/C45，读低 16 位数据；ACCESS 立即清零 |
| `0x11280150` | PCIe LTSSM status | `0x14 << 24`（L2_IDLE） |
| `0x11280154` | PCIe link status | `0x100`（PORT_LINKUP） |
| `0x11281000..0x11281fff` | PCIe config space | `0xffffffff`（无 endpoint） |
| SPI2 `0x11009000` | W25Q128 SPI NOR | READ ID `ef 40 18`，16MiB backing |
| `0x11f208dc..0x11f208eb` | MT7981 PHY efuse calib | 4 word 非零（`0x01010101`） |
| `0x11f20274..0x11f2027f` | MT7981 thermal efuse calib | 非零 |
| `0x18024204` | WMAC INT_MASK_CSR | 与 pending 相与后驱动 GIC IRQ 电平 |
| `0x18024410/40/00` | WMAC MCUQ WM/WA/FWDL ring | ring regs: desc_base/ring_size/cpu_idx/dma_idx |
| `0x18024500` | WMAC RXQ_MCU ring | MCU 响应事件写入 |
| `0x180600f0` | MT_TOP_MISC | FW state: 1=download, 7=ready |
| `0x1033fffc` | EIP97 global version | `0x9e61` |
| `0x10331ffc` | EIP206 PE version | `0x31ce` |
| `0x103313fc` | EIP96 version | `0x9f60` |
| `0x1032fff8` | EIP97 HIA options | `0x04000001` |
| `0x1032e01c` | EIP201 ring AIC0 version | `0x36c9` |
| `0x1032f604` | DSE thread stat | `0xf000` |
| PHY MMD (C22 reg 13/14) | 间接 MMD | phy0 VEND1 `0x17b=1`/`0x17a=0x100`; phy15 VEND1 `0x8009=2`，PMA `1.8=0x200`/`1.11=0x4000`/`1.21=1` |

DRAMC 的 CHB 区域 `0x10240000 ~ 0x1024ffff` 读/写会镜像到 CHA `0x1023xxxx`。

---

## 6. 调试方法

查看未建模 MMIO 访问（会记录到日志）：

```sh
qemu-system-aarch64 -M openwrt-one -nographic \
  -bios out/bootrom.bin \
  -drive if=none,id=nand,format=raw,file=out/nand-real.bin \
  -d unimp,guest_errors -D /tmp/openwrt-one-unimp.log
```

- `openwrt-one: unmodeled read/write ...`：落到 SoC fallback pad 的访问
- `openwrt-one: spim unknown op ...`：SPIM0 收到了模型未处理的 SPI-NAND opcode

### 参考源码

- QEMU 机器与模型：`hw/arm/openwrt_one.c`
- MTK SPIM 驱动寄存器定义：`plat/mediatek/apsoc_common/drivers/spi/mtk_spi.c`
- MTK SPI-NAND 驱动：`plat/mediatek/apsoc_common/drivers/spi_nand/mtk_spi_nand.c`
- MT7981 外设基址：`plat/mediatek/mt7981/include/reg_base.h`（`NFI_BASE=0x11005000`、`SPI0_BASE=0x1100a000`）
