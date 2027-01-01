# OpenWrt One 虚拟音频：MT7981 AFE (eTDM/I2S) + WM8960

改版硬件（第 1 期）对应的 QEMU 虚拟改板实现。目标是**兼容真实 OpenWrt 驱动**：原版
`mt7986-afe`、`wm8960` 与 `mt7986-wm8960` machine 驱动在虚拟板上直接工作，而不是自定义一套
`hexwitch-i2s` 设备。

## 启动参数

```
# 打开虚拟声卡（默认关闭，行为等同原板）
qemu-system-aarch64.exe -M openwrt-one,audio=on -audio none,id=audio0 ...

# 播放录成 WAV（无头验证）
-M openwrt-one,audio=on -audio wav,id=audio0,path=out.wav

# 实时播放到 Windows 宿主声卡
-M openwrt-one,audio=on -audio dsound,id=audio0
```

去掉 `audio=on`（或改为 `audio=off`）就**没有** AFE 和 WM8960：不会响应 AFE MMIO / IRQ 106，
I2C 总线上也没有 0x1a 设备，和原板行为一致。

## 模型组成

| 文件 | 说明 |
| --- | --- |
| `include/hw/arm/mt7981-afe.h` / `hw/arm/mt7981-afe.c` | MT7981/MT7986 AFE：DL0 播放 memif + VUL0 录音 memif + ETDM OUT5/IN5 + IRQ0..2 + QEMU 音频后端 |
| `include/hw/arm/wm8960.h` / `hw/arm/wm8960.c` | WM8960 I2C 从设备（0x1a）：7-bit 寄存器 + 9-bit 数据，写 0 到 RESET(0x0f) 恢复默认值；控制口只写不读（读返回 NACK） |
| `hw/arm/openwrt_one.c` | 机器属性 `audio=on/off`；audio=on 时映射 AFE @ `0x11210000`（size `0x9000`，GIC SPI 106）并在 i2c0 上挂 WM8960@0x1a |
| `openwrt-one/dts/openwrt-one-audio.dts` | Linux 侧设备树 overlay（AFE compatible `mediatek,mt7986-afe` + wm8960@1a + `sound_wm8960`） |

### 寄存器子集（对齐 Linux 6.18 `sound/soc/mediatek/mt7986/`）

- AFE memif（DL0 @ `0x3e40..0x3e60`，VUL0 @ `0x4220..0x4238`）：
  `BASE/END/CUR/CON0`；`CON0` 的 `MODE` 为采样率编码（48k = 10）、`MONO`、`HD_MODE`
  （0=S16，其余按 4 字节容器处理）
- ETDM：`ETDM_OUT5_CON0`（bit0 EN、bit_len/word_len/format/ch_num）、
  `ETDM_IN5_CON0`；只有 memif 的 `ON` 位和对应 ETDM 的 `EN` 位都置位时数据流才启动
- IRQ：`AFE_IRQ_MCU_EN` (`0x100`)、`STATUS` (`0x120`)、`CLR` (`0x128`)、
  `IRQn_MCU_CFG0/CFG1` (`0x140/0x144`、`0x148/0x14c`、`0x150/0x154`)；`CFG1` 是 period 帧数，
  每消费/产生 `period` 帧置一次状态位并拉高对应 GIC IRQ
- 数据面：播放时按 DL0 ring 线性读取 guest 内存 PCM → `audio_be_write`；录音时
  `audio_be_read` → 写入 VUL ring；`CUR` 寄存器实时反映硬件指针（ALSA `pointer` 回调依赖它）

## 已验证（裸机 smoke test）

`winbuild/afe-test/` 下的裸机测试程序直接按驱动寄存器序列操作 AFE：

- `-audio none`：DL0 播放指针前进并触发 IRQ0（`sts=1`）；VUL0 录音指针前进并触发 IRQ1
  （`sts=3`），`none` 后端录到全 0；`AFE_TEST PASS`
- `-audio wav,path=out.wav`：输出的 WAV 有 RIFF/WAVE 头，`data` 块非零，采样与输入的
  48 帧正弦表一致（经 QEMU 音频混音器重采样到 wav 后端默认 44.1k）

## 真机镜像侧仍需做的（Linux 构建机）

1. 用带以下包的 OpenWrt 镜像：
   `kmod-sound-soc-mt7986`、`kmod-sound-soc-wm8960`、`kmod-sound-soc-mt7986-wm8960`、
   `alsa-utils`
2. 设备树应用 `openwrt-one/dts/openwrt-one-audio.dts`（需 base DTB 带 `__symbols__` 的
   `afe` 标签，或用同等的 DTS 修改重新出镜像）
3. 启动后验证：
   ```
   aplay -l                 # 看到 mt7986-wm8960 声卡
   aplay -D hw:0,0 -f S16_LE -r 48000 -c 2 test.wav
   arecord -D hw:0,0 -f S16_LE -r 48000 -c 2 -d 3 /tmp/rec.wav
   ```
   QEMU 侧加 `-audio wav,path=out.wav` 检查 `out.wav` 非零；`arecord` 在 `-audio none`
   下应得到全 0 但大小正确的 WAV。

> 说明：当前 QEMU 只模拟到 AFE/ETDM + WM8960 控制口，I2S 引脚复用（pinctrl）在虚拟板上
> 由 `audio=on` 隐式满足；不做模拟 DAC/ADC 噪声与音量曲线，WM8960 寄存器用于驱动兼容和状态记录。
