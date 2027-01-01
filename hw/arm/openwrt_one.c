/*
 * Minimal OpenWrt One (MediaTek MT7981B) machine for QEMU
 *
 * Models: 2x Cortex-A53, GICv3 @ 0x0c000000/0x0c080000, 1GiB RAM @ 0x40000000,
 * ns16550 UART @ 0x11002000 (SPI 123), 256KiB SRAM @ 0x00100000,
 * MT7981 NFI (`mt7981-nfi` @ 0x11005000) + SNF MAC (`mt7981-snf` @ 0x11005500)
 * controllers, and a BootROM RAM region at 0x0 (loaded from -bios bootrom.bin).
 * BootROM drives SNF MAC READ_TO_CACHE + NFI custom DMA to load NAND pages
 * into SRAM. ECC/FDM auto-format is still simplified. PMIC/DDR training/UBI/
 * PCIe/Wi-Fi are NOT modelled.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qemu/units.h"
#include "qemu/bswap.h"
#include <zlib.h>
#include "qemu/error-report.h"
#include "qapi/error.h"
#include "qobject/qlist.h"
#include "qemu/log.h"
#include "hw/core/boards.h"
#include "hw/core/loader.h"
#include "hw/core/qdev.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/sysbus.h"
#include "hw/core/irq.h"
#include "hw/arm/boot.h"
#include "hw/arm/bsa.h"
#include "hw/arm/machines-qom.h"
#include "hw/sd/sd.h"
#include "hw/arm/mt7981-flash.h"
#include "hw/arm/mt7981-nfi.h"
#include "hw/arm/mt7981-snf.h"
#include "hw/arm/mt7981-spim.h"
#include "hw/arm/mtk-msdc.h"
#include "hw/arm/mt7981-wmac.h"
#include "hw/arm/mt7981-xhci.h"
#include "hw/usb/xhci.h"
#include "hw/arm/mt7981-eth.h"
#include "hw/arm/mt7981-i2c.h"
#include "hw/arm/mt7981-afe.h"
#include "hw/arm/wm8960.h"
#include "hw/arm/rtc-pcf8563.h"
#include "hw/i2c/i2c.h"
#include "hw/arm/mt7981-efuse.h"
#include "hw/arm/mt7981-pcie.h"
#include "hw/arm/mt7981-soc.h"
#include "hw/intc/arm_gic_common.h"
#include "hw/intc/arm_gicv3_common.h"
#include "hw/char/serial-mm.h"
#include "target/arm/arm-powerctl.h"
#include "target/arm/cpu-qom.h"
#include "target/arm/cpu.h"
#include "target/arm/gtimer.h"
#include "system/blockdev.h"
#include "system/block-backend-io.h"
#include "system/block-backend-global-state.h"
#include "system/device_tree.h"
#include "system/system.h"
#include "system/memory.h"
#include "system/reset.h"
#include "qemu/timer.h"

#define TYPE_OPENWRT_ONE_MACHINE MACHINE_TYPE_NAME("openwrt-one")
OBJECT_DECLARE_SIMPLE_TYPE(OpenWrtOneMachineState, OPENWRT_ONE_MACHINE)
#define TYPE_GL_MT6000_MACHINE MACHINE_TYPE_NAME("gl-mt6000")
#define TYPE_BPI_R4_MACHINE MACHINE_TYPE_NAME("bpi-r4")

#define OWONE_RAM_BASE      0x40000000ULL
#define OWONE_BOOTROM_BASE  0x00000000ULL
#define OWONE_SRAM_BASE     0x00100000ULL
#define OWONE_SRAM_SIZE     (256 * KiB)
#define OWONE_L2SRAM_BASE   0x00200000ULL
#define OWONE_L2SRAM_SIZE   (512 * KiB)
#define OWONE_GICD_BASE     0x0c000000ULL
#define OWONE_GICR_BASE     0x0c080000ULL
#define OWONE_SNFI_BASE     0x11005000ULL
#define OWONE_SNFI_SIZE     0x1000
#define OWONE_SPIM_BASE     0x1100a000ULL
#define OWONE_SPIM2_BASE    0x11009000ULL
#define OWONE_SPIM_SIZE     0x1000
#define OWONE_UART0_BASE    0x11002000ULL
#define OWONE_UART0_SIZE    0x1000
#define OWONE_UART0_IRQ     123
#define OWONE_NUM_IRQS      256

struct OpenWrtOneMachineState {
    MachineState parent_obj;
    struct arm_boot_info bootinfo;
    MemoryRegion sram;
    MemoryRegion l2sram;
    MemoryRegion ram_alias[4];
    MemoryRegion uart_pad;
    MemoryRegion bootrom;
    DeviceState *gic;
    DeviceState *spim_dev;
    DeviceState *spim2_dev;
    DeviceState *snfi_dev;
    DeviceState *snf_dev;
    DeviceState *soc_dev;
    DeviceState *i2c_dev;
    DeviceState *eth_dev;
    DeviceState *xhci_dev;
    DeviceState *afe_dev;

    Mt7981Nand *nand;
    Mt7981Nor *nor;
    bool efuse_fused;
    bool audio_on;
};

/* BootROM is supplied by the user via -bios bootrom.bin and loaded at 0x0. */

static uint64_t uart_pad_read(void *opaque, hwaddr addr, unsigned size)
{
    return 0;
}

static void uart_pad_write(void *opaque, hwaddr addr, uint64_t val, unsigned size)
{
}

static const MemoryRegionOps uart_pad_ops = {
    .read = uart_pad_read,
    .write = uart_pad_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 4,
};


/*
 * Machine-level reset: put the SoC/boot-path devices back to power-on state so
 * that a guest 'reboot' restarts at the BootROM and produces serial output
 * again (the model devices do not implement their own reset hooks).
 */

static void openwrt_one_reset_probe(void *opaque)
{
    CPUState *cs = CPU(first_cpu);
    ARMCPU *cpu = ARM_CPU(cs);
    error_report("reset probe: pc=%016" PRIx64 " halted=%d start_powered_off=%d power_state=%d",
                 cpu->env.pc, cs->halted, cs->start_powered_off, cpu->power_state);
    CPU_FOREACH(cs) {
        ARM_CPU(cs)->env.pc = 0;
    }
}
static void openwrt_one_reset(void *opaque)
{
    OpenWrtOneMachineState *s = opaque;
    static int call_count = 0;
    call_count++;
    error_report("openwrt_one_reset: call #%d", call_count);
    if (call_count <= 1) {
        return;
    }
    {
        CPUState *cs;
        CPU_FOREACH(cs) {
            ARM_CPU(cs)->env.pc = 0;
        }
    }
    static QEMUTimer *probe_t; if (!probe_t) probe_t = timer_new_ns(QEMU_CLOCK_VIRTUAL, (QEMUTimerCB *)openwrt_one_reset_probe, NULL); timer_mod(probe_t, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + 1000000LL);

    if (s->snf_dev) {
        Mt7981SnfState *snf = MT7981_SNF(s->snf_dev);
        memset(snf->regs, 0, sizeof(snf->regs));
        snf->current_page = 0;
        snf->current_page_valid = false;
        snf->nand_status = 0;
        snf->spi_cfg = 0;
    }
    if (s->snfi_dev) {
        Mt7981NfiState *nfi = MT7981_NFI(s->snfi_dev);
        memset(nfi->regs, 0, sizeof(nfi->regs));
        memset(nfi->page_buf, 0xff, sizeof(nfi->page_buf));
        nfi->ecc_error = false;
        mt7981_dma_channel_reset(&nfi->dma);
        nfi->dma_pending = false;
        nfi->dma_to_guest = false;
    }
    if (s->spim_dev) {
        Mt7981SpimState *sp = MT7981_SPIM(s->spim_dev);
        memset(sp->regs, 0, sizeof(sp->regs));
        sp->status1 = 0;
        sp->spi_cfg = 0;
        sp->pending_rx_len = 0;
        mt7981_dma_channel_reset(&sp->tx_dma);
        mt7981_dma_channel_reset(&sp->rx_dma);
    }
    if (s->spim2_dev) {
        Mt7981SpimState *sp = MT7981_SPIM(s->spim2_dev);
        memset(sp->regs, 0, sizeof(sp->regs));
        sp->status1 = 0;
        sp->spi_cfg = 0;
        sp->pending_rx_len = 0;
    }
    if (s->soc_dev) {
        Mt7981SocState *soc = MT7981_SOC(s->soc_dev);
        if (soc->regs) {
            g_hash_table_remove_all(soc->regs);
        }
    }
    if (s->i2c_dev) {
        Mt7981I2cState *i2c = MT7981_I2C(s->i2c_dev);
        memset(i2c->main_regs, 0, sizeof(i2c->main_regs));
        memset(i2c->dma_regs, 0, sizeof(i2c->dma_regs));
        i2c->status = 0;
    }
    if (s->eth_dev) {
        Mt7981EthState *eth = MT7981_ETH(s->eth_dev);
        if (eth->fe_regs) {
            memset(eth->fe_regs, 0, 0x80000);
        }
    }
}

static void openwrt_one_init(MachineState *machine)
{
    OpenWrtOneMachineState *s = OPENWRT_ONE_MACHINE(machine);
    MemoryRegion *sysmem = get_system_memory();
    unsigned int smp_cpus = machine->smp.cpus;
    DeviceState *gic;
    DeviceState *soc_dev;
    Mt7981SocState *soc;
    QList *redist_region_count;
    int i;

    bool is_mt7988 = object_dynamic_cast(OBJECT(machine), TYPE_BPI_R4_MACHINE) != NULL;
    bool is_mt7986 = object_dynamic_cast(OBJECT(machine), TYPE_GL_MT6000_MACHINE) != NULL;
    {
        unsigned int max_cpus = (is_mt7986 || is_mt7988) ? 4 : 2;
        if (smp_cpus < 1 || smp_cpus > max_cpus) {
            error_report("%s supports 1 to %u CPUs (got %u)",
                         is_mt7988 ? "bpi-r4" : is_mt7986 ? "gl-mt6000" : "openwrt-one",
                         max_cpus, smp_cpus);
            exit(1);
        }
    }

    memory_region_add_subregion(sysmem, OWONE_RAM_BASE, machine->ram);
    /* U-Boot get_ram_size() probes up to 4 GiB; expose repeated RAM aliases. */
    for (i = 0; i < ARRAY_SIZE(s->ram_alias); i++) {
        char *name = g_strdup_printf("openwrt-one.ram-alias-%d", i);

        memory_region_init_alias(&s->ram_alias[i], NULL, name,
                                 machine->ram, 0, machine->ram_size);
        g_free(name);
        memory_region_add_subregion(sysmem,
                                    OWONE_RAM_BASE + (i + 1) * machine->ram_size,
                                    &s->ram_alias[i]);
    }

    memory_region_init_ram(&s->sram, NULL, "openwrt-one.sram",
                           OWONE_SRAM_SIZE, &error_fatal);
    memory_region_add_subregion(sysmem, OWONE_SRAM_BASE, &s->sram);

    /* MT7981 L2 SRAM (TF-A: L2_SRAM_BASE=0x200000, L2_SRAM_SIZE=0x80000; BL2 runs at 0x201000) */
    memory_region_init_ram(&s->l2sram, NULL, "openwrt-one.l2sram",
                           OWONE_L2SRAM_SIZE, &error_fatal);
    memory_region_add_subregion(sysmem, OWONE_L2SRAM_BASE, &s->l2sram);

    memory_region_init_rom(&s->bootrom, NULL, "openwrt-one.bootrom",
                           64 * KiB, &error_fatal);
    memory_region_add_subregion(sysmem, OWONE_BOOTROM_BASE, &s->bootrom);
    if (machine->firmware) {
        rom_add_file_fixed(machine->firmware, OWONE_BOOTROM_BASE, 0);
    } else if (!machine->kernel_filename) {
        error_report("openwrt-one: boot ROM required: pass -bios bootrom.bin "
                     "(or -kernel Image ... to boot Linux directly)");
        exit(1);
    }

    soc_dev = qdev_new(TYPE_MT7981_SOC);
    qdev_prop_set_bit(soc_dev, "mt7988", is_mt7988);
    qdev_prop_set_uint32(soc_dev, "chip-id",
                         is_mt7988 ? 0x7988 : is_mt7986 ? 0x7986 : 0x7981);
    sysbus_realize_and_unref(SYS_BUS_DEVICE(soc_dev), &error_fatal);
    sysbus_mmio_map_overlap(SYS_BUS_DEVICE(soc_dev), 0, 0x10000000, -2);
    sysbus_mmio_map(SYS_BUS_DEVICE(soc_dev), 1, 0x08000000);
    soc = MT7981_SOC(soc_dev);
    s->soc_dev = soc_dev;

    {
        DeviceState *efuse = qdev_new(TYPE_MT7981_EFUSE);

        qdev_prop_set_bit(efuse, "fused", s->efuse_fused);
        sysbus_realize_and_unref(SYS_BUS_DEVICE(efuse), &error_fatal);
        sysbus_mmio_map(SYS_BUS_DEVICE(efuse), 0, 0x1ff00000);
    }
    if (!is_mt7988) {
        DeviceState *i2c = qdev_new(TYPE_MT7981_I2C);

        sysbus_realize_and_unref(SYS_BUS_DEVICE(i2c), &error_fatal);
        sysbus_mmio_map(SYS_BUS_DEVICE(i2c), 0, 0x11007000);
        sysbus_mmio_map(SYS_BUS_DEVICE(i2c), 1, 0x10217080);
        i2c_slave_create_simple(mt7981_i2c_get_bus(MT7981_I2C(i2c)),
                                TYPE_PCF8563, 0x51);
        if (s->audio_on) {
            i2c_slave_create_simple(mt7981_i2c_get_bus(MT7981_I2C(i2c)),
                                    TYPE_WM8960, 0x1a);
        }
        s->i2c_dev = i2c;
    }
    if (s->audio_on && !is_mt7988) {
        DeviceState *afe = qdev_new(TYPE_MT7981_AFE);

        sysbus_realize_and_unref(SYS_BUS_DEVICE(afe), &error_fatal);
        sysbus_mmio_map(SYS_BUS_DEVICE(afe), 0, 0x11210000);
        s->afe_dev = afe;
    }
    {
        static const hwaddr pcie_bases[] = {
            0x11280000, 0x11290000, 0x11300000, 0x11310000,
        };
        int npcie = is_mt7988 ? ARRAY_SIZE(pcie_bases) : 1;

        for (i = 0; i < npcie; i++) {
            DeviceState *pcie = qdev_new(TYPE_MT7981_PCIE);

            sysbus_realize_and_unref(SYS_BUS_DEVICE(pcie), &error_fatal);
            sysbus_mmio_map(SYS_BUS_DEVICE(pcie), 0, pcie_bases[i]);
        }
    }

    {
        DriveInfo *ndi = drive_get(IF_MTD, 0, 0);
        DeviceState *nand_dev;

        if (!ndi) {
            ndi = drive_get(IF_PFLASH, 0, 0);
        }
        if (!ndi) {
            ndi = drive_get(IF_NONE, 0, 0);
        }
        nand_dev = qdev_new(TYPE_MT7981_NAND);
        if (ndi) {
            qdev_prop_set_drive_err(nand_dev, "drive",
                                    blk_by_legacy_dinfo(ndi), &error_fatal);
        }
        qdev_realize_and_unref(nand_dev, NULL, &error_fatal);
        s->nand = MT7981_NAND(nand_dev);
    }
    s->nor = mt7981_nor_new();
    {
        DeviceState *snf = qdev_new(TYPE_MT7981_SNF);
        DeviceState *nfi = qdev_new(TYPE_MT7981_NFI);
        DeviceState *spim = qdev_new(TYPE_MT7981_SPIM);
        DeviceState *spim2 = qdev_new(TYPE_MT7981_SPIM);

        mt7981_snf_set_nand(MT7981_SNF(snf), s->nand);
        sysbus_realize_and_unref(SYS_BUS_DEVICE(snf), &error_fatal);
        sysbus_mmio_map(SYS_BUS_DEVICE(snf), 0, OWONE_SNFI_BASE + 0x500);
        mt7981_nfi_set_snf(MT7981_NFI(nfi), MT7981_SNF(snf));
        sysbus_realize_and_unref(SYS_BUS_DEVICE(nfi), &error_fatal);
        sysbus_mmio_map(SYS_BUS_DEVICE(nfi), 0, OWONE_SNFI_BASE);
        s->snfi_dev = nfi;
        s->snf_dev = snf;

        qdev_prop_set_bit(spim, "mt7988", is_mt7988);
        mt7981_spim_set_nand(MT7981_SPIM(spim), s->nand);
        sysbus_realize_and_unref(SYS_BUS_DEVICE(spim), &error_fatal);
        sysbus_mmio_map(SYS_BUS_DEVICE(spim), 0,
                        is_mt7988 ? 0x11007000ULL : OWONE_SPIM_BASE);

        qdev_prop_set_bit(spim2, "nor", true);
        mt7981_spim_set_nor(MT7981_SPIM(spim2), s->nor);
        sysbus_realize_and_unref(SYS_BUS_DEVICE(spim2), &error_fatal);
        sysbus_mmio_map(SYS_BUS_DEVICE(spim2), 0, OWONE_SPIM2_BASE);

        s->spim_dev = spim;
        s->spim2_dev = spim2;
    }

    {
        DeviceState *xhci = qdev_new(TYPE_XHCI_SYSBUS);
        DeviceState *ippc = qdev_new(TYPE_MT7981_XHCI);

        qdev_prop_set_uint32(xhci, "slots", 32);
        qdev_prop_set_uint32(xhci, "p2", 1);
        qdev_prop_set_uint32(xhci, "p3", 0);
        sysbus_realize_and_unref(SYS_BUS_DEVICE(xhci), &error_fatal);
        sysbus_mmio_map(SYS_BUS_DEVICE(xhci), 0, 0x11200000);
        sysbus_realize_and_unref(SYS_BUS_DEVICE(ippc), &error_fatal);
        sysbus_mmio_map_overlap(SYS_BUS_DEVICE(ippc), 0, 0x11203e00, 1);
        s->xhci_dev = xhci;
    }
    {
        DeviceState *eth = qdev_new(TYPE_MT7981_ETH);

        sysbus_realize_and_unref(SYS_BUS_DEVICE(eth), &error_fatal);
        sysbus_mmio_map(SYS_BUS_DEVICE(eth), 0, 0x15100000);
        sysbus_mmio_map(SYS_BUS_DEVICE(eth), 1, 0x10060000);
        sysbus_mmio_map(SYS_BUS_DEVICE(eth), 2, 0x10070000);
        s->eth_dev = eth;
    }

    /* CPUs: 2x Cortex-A53, PSCI SMC */
    for (i = 0; i < smp_cpus; i++) {
        Object *cpuobj = object_new(machine->cpu_type);
        CPUState *cs = CPU(cpuobj);
        uint64_t mpidr = arm_build_mp_affinity(i, GICV3_TARGETLIST_BITS);

        cs->cpu_index = i;
        mt7981_soc_set_cpu_mpidr(soc, i, mpidr);
        if (is_mt7988) {
            /* QEMU has no cortex-a73; use a72 with generic MIDR to skip A73-only errata. */
            qdev_prop_set_uint64(DEVICE(cpuobj), "midr", 0x410fd000ULL);
        }
        object_property_set_int(cpuobj, "mp-affinity", mpidr, &error_abort);
        object_property_set_bool(cpuobj, "start-powered-off", i != 0, &error_fatal);
        object_property_set_bool(cpuobj, "has_el3", true, NULL);
        if (object_property_find(cpuobj, "has_el2")) {
            object_property_set_bool(cpuobj, "has_el2", true, NULL);
        }
        object_property_set_link(cpuobj, "memory", OBJECT(sysmem),
                                 &error_abort);
        qdev_realize(DEVICE(cpuobj), NULL, &error_fatal);
        object_unref(cpuobj);
    }

    /* On-chip GICv3: GICD @ 0x0c000000, GICR @ 0x0c080000 */
    gic = qdev_new(gicv3_class_name());
    s->gic = gic;
    qdev_prop_set_uint32(gic, "revision", 3);
    qdev_prop_set_uint32(gic, "num-cpu", smp_cpus);
    qdev_prop_set_uint32(gic, "num-irq", OWONE_NUM_IRQS + GIC_INTERNAL);
    redist_region_count = qlist_new();
    qlist_append_int(redist_region_count, smp_cpus);
    qdev_prop_set_array(gic, "redist-region-count", redist_region_count);
    sysbus_realize_and_unref(SYS_BUS_DEVICE(gic), &error_fatal);
    sysbus_mmio_map(SYS_BUS_DEVICE(gic), 0, OWONE_GICD_BASE);
    sysbus_mmio_map(SYS_BUS_DEVICE(gic), 1, OWONE_GICR_BASE);
    sysbus_connect_irq(SYS_BUS_DEVICE(s->snfi_dev), 0,
                       qdev_get_gpio_in(gic, 121));
    sysbus_connect_irq(SYS_BUS_DEVICE(s->spim_dev), 0,
                       qdev_get_gpio_in(gic, 140));
    sysbus_connect_irq(SYS_BUS_DEVICE(s->spim2_dev), 0,
                       qdev_get_gpio_in(gic, 142));
    if (s->i2c_dev) {
        sysbus_connect_irq(SYS_BUS_DEVICE(s->i2c_dev), 0,
                           qdev_get_gpio_in(gic, 136));
    }
    if (s->xhci_dev) {
        sysbus_connect_irq(SYS_BUS_DEVICE(s->xhci_dev), 0,
                           qdev_get_gpio_in(gic, 32 + 82));
    }
    if (s->afe_dev) {
        sysbus_connect_irq(SYS_BUS_DEVICE(s->afe_dev), 0,
                           qdev_get_gpio_in(gic, 106));
    }
    for (i = 0; i < 4; i++) {
        sysbus_connect_irq(SYS_BUS_DEVICE(s->eth_dev), i,
                           qdev_get_gpio_in(gic, 196 + i));
    }
    {
        DeviceState *wmac = qdev_new(TYPE_MT7981_WMAC);

        sysbus_realize_and_unref(SYS_BUS_DEVICE(wmac), &error_fatal);
        sysbus_mmio_map_overlap(SYS_BUS_DEVICE(wmac), 0, 0x18000000, -1);
        sysbus_connect_irq(SYS_BUS_DEVICE(wmac), 0,
                           qdev_get_gpio_in(gic, 213));
    }

    /* Wire GICv3 <-> CPUs (timers, maintenance, PMU, IRQ/FIQ/NMI) */
    for (i = 0; i < smp_cpus; i++) {
        DeviceState *cpudev = DEVICE(qemu_get_cpu(i));
        int intidbase = OWONE_NUM_IRQS + i * GIC_INTERNAL;
        const int timer_irq[] = {
            [GTIMER_PHYS] = ARCH_TIMER_NS_EL1_IRQ,
            [GTIMER_VIRT] = ARCH_TIMER_VIRT_IRQ,
            [GTIMER_HYP]  = ARCH_TIMER_NS_EL2_IRQ,
            [GTIMER_SEC]  = ARCH_TIMER_S_EL1_IRQ,
            [GTIMER_HYPVIRT] = ARCH_TIMER_NS_EL2_VIRT_IRQ,
        };
        unsigned int irq;

        for (irq = 0; irq < ARRAY_SIZE(timer_irq); irq++) {
            qdev_connect_gpio_out(cpudev, irq,
                                  qdev_get_gpio_in(gic,
                                                   intidbase + timer_irq[irq]));
        }
        qdev_connect_gpio_out_named(cpudev, "gicv3-maintenance-interrupt", 0,
                                    qdev_get_gpio_in(gic, intidbase +
                                                     ARCH_GIC_MAINT_IRQ));
        qdev_connect_gpio_out_named(cpudev, "pmu-interrupt", 0,
                                    qdev_get_gpio_in(gic, intidbase +
                                                     VIRTUAL_PMU_IRQ));
        sysbus_connect_irq(SYS_BUS_DEVICE(gic), i,
                           qdev_get_gpio_in(cpudev, ARM_CPU_IRQ));
        sysbus_connect_irq(SYS_BUS_DEVICE(gic), i + smp_cpus,
                           qdev_get_gpio_in(cpudev, ARM_CPU_FIQ));
        sysbus_connect_irq(SYS_BUS_DEVICE(gic), i + 2 * smp_cpus,
                           qdev_get_gpio_in(cpudev, ARM_CPU_VIRQ));
        sysbus_connect_irq(SYS_BUS_DEVICE(gic), i + 3 * smp_cpus,
                           qdev_get_gpio_in(cpudev, ARM_CPU_VFIQ));
        sysbus_connect_irq(SYS_BUS_DEVICE(gic), i + 4 * smp_cpus,
                           qdev_get_gpio_in(cpudev, ARM_CPU_NMI));
        sysbus_connect_irq(SYS_BUS_DEVICE(gic), i + 5 * smp_cpus,
                           qdev_get_gpio_in(cpudev, ARM_CPU_VINMI));
    }

    /* MT7981/MT7986 UART0 @ 0x11002000; MT7988/BPI-R4 UART0 @ 0x11000000. */
    {
        uint64_t uart_base = is_mt7988 ? 0x11000000ULL : OWONE_UART0_BASE;
        memory_region_init_io(&s->uart_pad, NULL, &uart_pad_ops, NULL,
                              "openwrt-one.uart-pad", OWONE_UART0_SIZE);
        memory_region_add_subregion_overlap(sysmem, uart_base,
                                            &s->uart_pad, -1);
        serial_mm_init(sysmem, uart_base, 2,
                       qdev_get_gpio_in(gic, OWONE_UART0_IRQ), 115200,
                       serial_hd(0), DEVICE_LITTLE_ENDIAN);
    }

    if (object_dynamic_cast(OBJECT(machine), TYPE_GL_MT6000_MACHINE) ||
        is_mt7988) {
        DriveInfo *di;
        DeviceState *card;
        DeviceState *msdc = qdev_new(TYPE_MTK_MSDC);
        BusState *sd_bus;

        sysbus_realize_and_unref(SYS_BUS_DEVICE(msdc), &error_fatal);
        sysbus_mmio_map_overlap(SYS_BUS_DEVICE(msdc), 0, 0x11230000, -1);
        sysbus_connect_irq(SYS_BUS_DEVICE(msdc), 0,
                           qdev_get_gpio_in(gic, 143));
        sd_bus = qdev_get_child_bus(msdc, "sd-bus");

        di = drive_get(IF_SD, 0, 0);
        if (di) {
            card = qdev_new(TYPE_EMMC);
            if (is_mt7986 || is_mt7988) {
                qdev_prop_set_uint64(card, "boot-partition-size", 4 * MiB);
            }
            qdev_prop_set_drive_err(card, "drive", blk_by_legacy_dinfo(di),
                                    &error_fatal);
            qdev_realize_and_unref(card, sd_bus, &error_fatal);
        }
    }

    s->bootinfo.ram_size = machine->ram_size;
    s->bootinfo.board_id = -1;
    s->bootinfo.loader_start = OWONE_RAM_BASE;
    qemu_register_reset(openwrt_one_reset, s);
    s->bootinfo.psci_conduit = QEMU_PSCI_CONDUIT_SMC;
    arm_load_kernel(ARM_CPU(first_cpu), machine, &s->bootinfo);
}

static bool openwrt_one_get_efuse_fused(Object *obj, Error **errp)
{
    return OPENWRT_ONE_MACHINE(obj)->efuse_fused;
}

static void openwrt_one_set_efuse_fused(Object *obj, bool value, Error **errp)
{
    OPENWRT_ONE_MACHINE(obj)->efuse_fused = value;
}

static bool openwrt_one_get_audio(Object *obj, Error **errp)
{
    return OPENWRT_ONE_MACHINE(obj)->audio_on;
}

static void openwrt_one_set_audio(Object *obj, bool value, Error **errp)
{
    OPENWRT_ONE_MACHINE(obj)->audio_on = value;
}

static void openwrt_one_class_init(ObjectClass *oc, const void *data)
{
    MachineClass *mc = MACHINE_CLASS(oc);

    mc->desc = "OpenWrt One (MT7981B) minimal QEMU machine";
    mc->init = openwrt_one_init;
    mc->max_cpus = 2;
    mc->min_cpus = 1;
    mc->default_cpus = 2;
    mc->default_ram_size = 1024 * MiB;
    mc->default_ram_id = "openwrt-one.ram";
    mc->default_cpu_type = ARM_CPU_TYPE_NAME("cortex-a53");

    object_class_property_add_bool(oc, "efuse-fused",
                                   openwrt_one_get_efuse_fused,
                                   openwrt_one_set_efuse_fused);
    object_class_property_set_description(oc, "efuse-fused",
        "Simulate burned secure-boot eFuse (0=unfused, 1=fused); default off");
    object_class_property_add_bool(oc, "audio",
                                   openwrt_one_get_audio,
                                   openwrt_one_set_audio);
    object_class_property_set_description(oc, "audio",
        "Enable the virtual MT7981 AFE (eTDM/I2S) + WM8960 codec at I2C 0x1a; default off");
}

static void bpi_r4_class_init(ObjectClass *oc, const void *data)
{
    MachineClass *mc = MACHINE_CLASS(oc);

    mc->desc = "Banana Pi BPI-R4 (MT7988A) minimal QEMU machine";
    mc->init = openwrt_one_init;
    mc->max_cpus = 4;
    mc->min_cpus = 1;
    mc->default_cpus = 4;
    mc->default_ram_size = 2048 * MiB;
    mc->default_ram_id = "bpi-r4.ram";
    mc->alias = "mt7988";
    mc->default_cpu_type = ARM_CPU_TYPE_NAME("cortex-a72");
}

static void gl_mt6000_class_init(ObjectClass *oc, const void *data)
{
    MachineClass *mc = MACHINE_CLASS(oc);

    mc->desc = "GL.iNet GL-MT6000 (MT7986A) minimal QEMU machine";
    mc->init = openwrt_one_init;
    mc->max_cpus = 4;
    mc->min_cpus = 1;
    mc->default_cpus = 4;
    mc->default_ram_size = 1024 * MiB;
    mc->default_ram_id = "gl-mt6000.ram";
    mc->alias = "mt7986";
    mc->default_cpu_type = ARM_CPU_TYPE_NAME("cortex-a53");
}

static const TypeInfo openwrt_one_machine_types[] = {
    {
        .name = TYPE_OPENWRT_ONE_MACHINE,
        .parent = TYPE_MACHINE,
        .instance_size = sizeof(OpenWrtOneMachineState),
        .class_init = openwrt_one_class_init,
        .interfaces = (const InterfaceInfo[]) {
            { TYPE_TARGET_AARCH64_MACHINE },
            { }
        },
    },
    {
        .name = TYPE_GL_MT6000_MACHINE,
        .parent = TYPE_OPENWRT_ONE_MACHINE,
        .instance_size = sizeof(OpenWrtOneMachineState),
        .class_init = gl_mt6000_class_init,
        .interfaces = (const InterfaceInfo[]) {
            { TYPE_TARGET_AARCH64_MACHINE },
            { }
        },
    },
    {
        .name = TYPE_BPI_R4_MACHINE,
        .parent = TYPE_OPENWRT_ONE_MACHINE,
        .instance_size = sizeof(OpenWrtOneMachineState),
        .class_init = bpi_r4_class_init,
        .interfaces = (const InterfaceInfo[]) {
            { TYPE_TARGET_AARCH64_MACHINE },
            { }
        },
    },
};

DEFINE_TYPES(openwrt_one_machine_types)
