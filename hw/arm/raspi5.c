/*
 * Minimal Raspberry Pi 5 (BCM2712) machine for QEMU
 *
 * Models 4x Cortex-A76, RAM at 0x0, GIC-400 (GICv2) at 0x7fff9000,
 * PL011 UART10 at 0x7d001000 and PSCI SMC. Real RP1 PCIe southbridge,
 * SPI EEPROM boot and most BCM2712 peripherals are NOT modelled yet.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qemu/units.h"
#include "qapi/error.h"
#include "qemu/error-report.h"
#include "hw/core/boards.h"
#include "hw/core/irq.h"
#include "hw/core/sysbus.h"
#include "hw/arm/boot.h"
#include "hw/arm/raspi5-boot.h"
#include "hw/arm/bcm2712-pinctrl.h"
#include "hw/arm/bcm2712-sdhci-cfg.h"
#include "hw/arm/bcm2712-rng.h"
#include "hw/arm/bcm2712-avs.h"
#include "hw/arm/bcm2712-gpio.h"
#include "hw/arm/bcm2712-pm.h"
#include "hw/arm/machines-qom.h"
#include "hw/char/pl011.h"
#include "hw/core/qdev-properties.h"
#include "hw/net/cadence_gem.h"
#include "hw/usb/xhci.h"
#include "hw/i2c/designware_i2c.h"
#include "hw/i2c/i2c.h"
#include "hw/arm/rtc-pcf8563.h"
#include "hw/arm/rp1-adc.h"
#include "hw/arm/rp1-gpio.h"
#include "hw/arm/rp1-pcie.h"
#include "hw/arm/rp1-pwm.h"
#include "hw/arm/rp1-spi.h"
#include "hw/pci-host/gpex.h"
#include "hw/pci/pci.h"
#include "net/net.h"
#include "hw/sd/sd.h"
#include "hw/sd/sdhci.h"
#include "hw/intc/arm_gic.h"
#include "hw/intc/arm_gic_common.h"
#include "target/arm/cpu-qom.h"
#include "target/arm/cpu.h"
#include "target/arm/gtimer.h"
#include "system/memory.h"
#include "system/blockdev.h"
#include "system/address-spaces.h"
#include "system/device_tree.h"
#include <libfdt.h>
#include "system/system.h"

#define TYPE_RASPI5_MACHINE MACHINE_TYPE_NAME("raspi5")
OBJECT_DECLARE_SIMPLE_TYPE(Raspi5MachineState, RASPI5_MACHINE)

#define R5_RAM_BASE          0x00000000ULL
#define R5_HIGH_RAM_BASE     0x100000000ULL
#define R5_LOW_RAM_MAX       (1024ULL * MiB)
#define R5_GIC_DIST_BASE     0x7fff9000ULL
#define R5_GIC_CPU_BASE      0x7fffa000ULL
#define R5_GIC_VIFACE_BASE   0x7fffc000ULL
#define R5_GIC_VCPU_BASE     0x7fffe000ULL
#define R5_GIC_VIFACE_OTHER(cpu) (R5_GIC_VIFACE_BASE + 0x1000 + (cpu) * 0x200)
#define R5_PL011_BASE        0x7d001000ULL
#define R5_PL011_IRQ         121
#define R5_SDHCI_BASE        0x1000fff000ULL
#define R5_SDHCI_CFG_BASE    0x1000fff400ULL
#define R5_SDHCI_IRQ         273
#define R5_PINCTRL_BASE      0x7d504100ULL
#define R5_PM_BASE           0x7d200000ULL
#define R5_RNG_BASE          0x7d208000ULL
#define R5_AVS_BASE          0x7d542000ULL
#define R5_GPIO_BASE         0x7d508500ULL
#define R5_GPIO_AON_BASE     0x7d517c00ULL
#define R5_GPIO_IRQ          244
#define R5_ETH_BASE          0x1f00100000ULL
#define R5_ETH_IRQ           280
#define R5_XHCI_BASE         0x1f00200000ULL
#define R5_XHCI_IRQ          281
#define R5_RP1_UART0_BASE    0x1f00030000ULL
#define R5_RP1_UART0_IRQ     282
#define R5_RP1_I2C_BASE(n)   (0x1f00070000ULL + (n) * 0x4000ULL)
#define R5_RP1_I2C_IRQ(n)    (283 + (n))
#define R5_RP1_GPIO_BASE     0x1f000d0000ULL
#define R5_RP1_GPIO_IRQ      290
#define R5_RP1_PWM_BASE(n)   (0x1f00098000ULL + (n) * 0x4000ULL)
#define R5_RP1_ADC_BASE      0x1f000c8000ULL
#define R5_RP1_SPI_BASE(n)   ((n) == 8 ? 0x1f0004c000ULL : \
                              0x1f00050000ULL + (n) * 0x4000ULL)
#define R5_RP1_UART_BASE(n)  (0x1f00034000ULL + ((n) - 1) * 0x4000ULL)
#define R5_RP1_UART_IRQ(n)   (304 + (n))
#define R5_PCIE_ECAM_BASE    0x40000000ULL
#define R5_PCIE_ECAM_SIZE    0x00100000ULL
#define R5_PCIE_MMIO_BASE    0x50000000ULL
#define R5_PCIE_MMIO_SIZE    0x08000000ULL
#define R5_PCIE_PIO_BASE     0x5f000000ULL
#define R5_PCIE_IRQ_BASE     310
#define R5_NUM_SPI_IRQS      320
#define R5_NUM_IRQS          (R5_NUM_SPI_IRQS + GIC_INTERNAL)
#define R5_GIC_MAINT_IRQ     9
#define R5_GIC_TIMER_NS_EL2  10
#define R5_GIC_TIMER_VIRT    11
#define R5_GIC_TIMER_S_EL1   13
#define R5_GIC_TIMER_NS_EL1  14
#define R5_GIC_PMU_IRQ       7

struct Raspi5MachineState {
    MachineState parent_obj;
    struct arm_boot_info bootinfo;
    DeviceState *gic;
    MemoryRegion ram_low;
    MemoryRegion ram_high;
    uint64_t high_ram_size;
};

#define PPI(cpu, irq) (R5_NUM_SPI_IRQS + (cpu) * GIC_INTERNAL + GIC_NR_SGIS + (irq))

static void raspi5_modify_dtb(const struct arm_boot_info *info, void *fdt)
{
    Raspi5MachineState *s = container_of(info, Raspi5MachineState, bootinfo);
    uint32_t acells, scells;
    char *node;

    if (!s->high_ram_size) {
        return;
    }
    acells = qemu_fdt_getprop_cell(fdt, "/", "#address-cells", NULL, &error_fatal);
    scells = qemu_fdt_getprop_cell(fdt, "/", "#size-cells", NULL, &error_fatal);
    node = g_strdup_printf("/memory@%" PRIx64, (uint64_t)R5_HIGH_RAM_BASE);
    qemu_fdt_add_subnode(fdt, node);
    qemu_fdt_setprop_string(fdt, node, "device_type", "memory");
    qemu_fdt_setprop_sized_cells(fdt, node, "reg",
                                 acells, R5_HIGH_RAM_BASE,
                                 scells, s->high_ram_size);
    g_free(node);
}

static void *raspi5_get_dtb(const struct arm_boot_info *info, int *size)
{
    size_t len;
    const unsigned char *dtb = raspi5_qemu_dtb(&len);
    int bufsize = len + 8 * KiB;
    void *copy = g_malloc(bufsize);

    if (fdt_open_into(dtb, copy, bufsize) != 0) {
        g_free(copy);
        return NULL;
    }
    *size = fdt_totalsize(copy);
    return copy;
}

static void raspi5_init(MachineState *machine)
{
    Raspi5MachineState *s = RASPI5_MACHINE(machine);
    MemoryRegion *sysmem = get_system_memory();
    unsigned int smp_cpus = machine->smp.cpus;
    DeviceState *gic;
    BlockBackend *sd_blk = NULL;
    bool sd_boot = false;
    int i;

    if (smp_cpus < 1 || smp_cpus > 4) {
        error_report("raspi5 supports 1 to 4 CPUs (got %u)", smp_cpus);
        exit(1);
    }

    {
        uint64_t low_size = MIN((uint64_t)machine->ram_size, R5_LOW_RAM_MAX);
        memory_region_init_alias(&s->ram_low, NULL, "raspi5.ram-low",
                                 machine->ram, 0, low_size);
        memory_region_add_subregion(sysmem, R5_RAM_BASE, &s->ram_low);
        if (machine->ram_size > R5_LOW_RAM_MAX) {
            s->high_ram_size = machine->ram_size - R5_LOW_RAM_MAX;
            memory_region_init_alias(&s->ram_high, NULL, "raspi5.ram-high",
                                     machine->ram, R5_LOW_RAM_MAX,
                                     s->high_ram_size);
            memory_region_add_subregion(sysmem, R5_HIGH_RAM_BASE, &s->ram_high);
        }
    }

    for (i = 0; i < smp_cpus; i++) {
        Object *cpuobj = object_new(machine->cpu_type);
        CPUState *cs = CPU(cpuobj);
        uint64_t mpidr = i;

        cs->cpu_index = i;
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

    gic = qdev_new(TYPE_ARM_GIC);
    s->gic = gic;
    qdev_prop_set_uint32(gic, "revision", 2);
    qdev_prop_set_uint32(gic, "num-cpu", smp_cpus);
    qdev_prop_set_uint32(gic, "num-irq", R5_NUM_IRQS);
    qdev_prop_set_bit(gic, "has-virtualization-extensions", true);
    sysbus_realize_and_unref(SYS_BUS_DEVICE(gic), &error_fatal);

    sysbus_mmio_map(SYS_BUS_DEVICE(gic), 0, R5_GIC_DIST_BASE);
    sysbus_mmio_map(SYS_BUS_DEVICE(gic), 1, R5_GIC_CPU_BASE);
    sysbus_mmio_map(SYS_BUS_DEVICE(gic), 2, R5_GIC_VIFACE_BASE);
    sysbus_mmio_map(SYS_BUS_DEVICE(gic), 3, R5_GIC_VCPU_BASE);
    for (i = 0; i < smp_cpus; i++) {
        sysbus_mmio_map(SYS_BUS_DEVICE(gic), 4 + i, R5_GIC_VIFACE_OTHER(i));
    }

    for (i = 0; i < smp_cpus; i++) {
        DeviceState *cpudev = DEVICE(qemu_get_cpu(i));
        const int timer_irq[] = {
            [GTIMER_PHYS] = R5_GIC_TIMER_NS_EL1,
            [GTIMER_VIRT] = R5_GIC_TIMER_VIRT,
            [GTIMER_HYP]  = R5_GIC_TIMER_NS_EL2,
            [GTIMER_SEC]  = R5_GIC_TIMER_S_EL1,
        };
        unsigned int irq;

        for (irq = 0; irq < ARRAY_SIZE(timer_irq); irq++) {
            qdev_connect_gpio_out(cpudev, irq,
                                  qdev_get_gpio_in(gic, PPI(i, timer_irq[irq])));
        }
        qdev_connect_gpio_out_named(cpudev, "pmu-interrupt", 0,
                                    qdev_get_gpio_in(gic, PPI(i, R5_GIC_PMU_IRQ)));
        sysbus_connect_irq(SYS_BUS_DEVICE(gic), i,
                           qdev_get_gpio_in(cpudev, ARM_CPU_IRQ));
        sysbus_connect_irq(SYS_BUS_DEVICE(gic), i + smp_cpus,
                           qdev_get_gpio_in(cpudev, ARM_CPU_FIQ));
        sysbus_connect_irq(SYS_BUS_DEVICE(gic), i + 2 * smp_cpus,
                           qdev_get_gpio_in(cpudev, ARM_CPU_VIRQ));
        sysbus_connect_irq(SYS_BUS_DEVICE(gic), i + 3 * smp_cpus,
                           qdev_get_gpio_in(cpudev, ARM_CPU_VFIQ));
        sysbus_connect_irq(SYS_BUS_DEVICE(gic), i + 4 * smp_cpus,
                           qdev_get_gpio_in(gic, PPI(i, R5_GIC_MAINT_IRQ)));
    }

    pl011_create(R5_PL011_BASE, qdev_get_gpio_in(gic, R5_PL011_IRQ),
                 serial_hd(0));
    pl011_create(R5_RP1_UART0_BASE, qdev_get_gpio_in(gic, R5_RP1_UART0_IRQ),
                 serial_hd(1));

    for (i = 1; i <= 5; i++) {
        pl011_create(R5_RP1_UART_BASE(i),
                     qdev_get_gpio_in(gic, R5_RP1_UART_IRQ(i)),
                     serial_hd(i + 1));
    }

    {
        DeviceState *gpex = qdev_new(TYPE_GPEX_HOST);
        MemoryRegion *ecam_alias, *ecam_reg;
        MemoryRegion *mmio_alias, *mmio_reg;
        PCIHostState *pci;

        sysbus_realize_and_unref(SYS_BUS_DEVICE(gpex), &error_fatal);

        ecam_reg = sysbus_mmio_get_region(SYS_BUS_DEVICE(gpex), 0);
        ecam_alias = g_new0(MemoryRegion, 1);
        memory_region_init_alias(ecam_alias, OBJECT(gpex),
                                 "raspi5-pcie-ecam", ecam_reg, 0,
                                 R5_PCIE_ECAM_SIZE);
        memory_region_add_subregion(sysmem, R5_PCIE_ECAM_BASE, ecam_alias);

        mmio_reg = sysbus_mmio_get_region(SYS_BUS_DEVICE(gpex), 1);
        mmio_alias = g_new0(MemoryRegion, 1);
        memory_region_init_alias(mmio_alias, OBJECT(gpex),
                                 "raspi5-pcie-mmio", mmio_reg,
                                 R5_PCIE_MMIO_BASE, R5_PCIE_MMIO_SIZE);
        memory_region_add_subregion(sysmem, R5_PCIE_MMIO_BASE, mmio_alias);

        sysbus_mmio_map(SYS_BUS_DEVICE(gpex), 2, R5_PCIE_PIO_BASE);

        for (i = 0; i < PCI_NUM_PINS; i++) {
            sysbus_connect_irq(SYS_BUS_DEVICE(gpex), i,
                               qdev_get_gpio_in(gic, R5_PCIE_IRQ_BASE + i));
            gpex_set_irq_num(GPEX_HOST(gpex), i, R5_PCIE_IRQ_BASE + i);
        }

        pci = PCI_HOST_BRIDGE(gpex);
        pci_create_simple(pci->bus, PCI_DEVFN(1, 0), TYPE_RP1_PCIE);
    }

    {
        DeviceState *pm = qdev_new(TYPE_BCM2712_PM);
        DeviceState *rng = qdev_new(TYPE_BCM2712_RNG);
        DeviceState *avs = qdev_new(TYPE_BCM2712_AVS);
        DeviceState *gio = qdev_new(TYPE_BCM2712_GPIO);
        DeviceState *gio_aon = qdev_new(TYPE_BCM2712_GPIO);

        sysbus_realize_and_unref(SYS_BUS_DEVICE(pm), &error_fatal);
        sysbus_mmio_map(SYS_BUS_DEVICE(pm), 0, R5_PM_BASE);
        sysbus_realize_and_unref(SYS_BUS_DEVICE(rng), &error_fatal);
        sysbus_mmio_map(SYS_BUS_DEVICE(rng), 0, R5_RNG_BASE);
        sysbus_realize_and_unref(SYS_BUS_DEVICE(avs), &error_fatal);
        sysbus_mmio_map(SYS_BUS_DEVICE(avs), 0, R5_AVS_BASE);
        sysbus_realize_and_unref(SYS_BUS_DEVICE(gio), &error_fatal);
        sysbus_mmio_map(SYS_BUS_DEVICE(gio), 0, R5_GPIO_BASE);
        sysbus_connect_irq(SYS_BUS_DEVICE(gio), 0,
                           qdev_get_gpio_in(gic, R5_GPIO_IRQ));
        sysbus_realize_and_unref(SYS_BUS_DEVICE(gio_aon), &error_fatal);
        sysbus_mmio_map(SYS_BUS_DEVICE(gio_aon), 0, R5_GPIO_AON_BASE);
    }

    {
        DeviceState *gem = qdev_new(TYPE_CADENCE_GEM);

        qemu_configure_nic_device(gem, true, "cadence_gem");
        object_property_set_int(OBJECT(gem), "phy-addr", 1, &error_abort);
        sysbus_realize_and_unref(SYS_BUS_DEVICE(gem), &error_fatal);
        sysbus_mmio_map(SYS_BUS_DEVICE(gem), 0, R5_ETH_BASE);
        sysbus_connect_irq(SYS_BUS_DEVICE(gem), 0,
                           qdev_get_gpio_in(gic, R5_ETH_IRQ));
    }

    {
        DeviceState *xhci = qdev_new(TYPE_XHCI_SYSBUS);

        qdev_prop_set_uint32(xhci, "slots", XHCI_MAXSLOTS);
        qdev_prop_set_uint32(xhci, "p2", 4);
        qdev_prop_set_uint32(xhci, "p3", 4);
        sysbus_realize_and_unref(SYS_BUS_DEVICE(xhci), &error_fatal);
        sysbus_mmio_map(SYS_BUS_DEVICE(xhci), 0, R5_XHCI_BASE);
        sysbus_connect_irq(SYS_BUS_DEVICE(xhci), 0,
                           qdev_get_gpio_in(gic, R5_XHCI_IRQ));
    }

    for (i = 0; i < 7; i++) {
        DeviceState *i2c = qdev_new(TYPE_DESIGNWARE_I2C);

        sysbus_realize_and_unref(SYS_BUS_DEVICE(i2c), &error_fatal);
        sysbus_mmio_map(SYS_BUS_DEVICE(i2c), 0, R5_RP1_I2C_BASE(i));
        sysbus_connect_irq(SYS_BUS_DEVICE(i2c), 0,
                           qdev_get_gpio_in(gic, R5_RP1_I2C_IRQ(i)));
        if (i == 0) {
            i2c_slave_create_simple(DESIGNWARE_I2C(i2c)->bus,
                                    TYPE_PCF8563, 0x51);
        }
    }

    {
        DeviceState *gpio = qdev_new(TYPE_RP1_GPIO);

        sysbus_realize_and_unref(SYS_BUS_DEVICE(gpio), &error_fatal);
        sysbus_mmio_map(SYS_BUS_DEVICE(gpio), 0, R5_RP1_GPIO_BASE);
        sysbus_mmio_map(SYS_BUS_DEVICE(gpio), 1, R5_RP1_GPIO_BASE + 0x10000ULL);
        sysbus_mmio_map(SYS_BUS_DEVICE(gpio), 2, R5_RP1_GPIO_BASE + 0x20000ULL);
        for (i = 0; i < 3; i++) {
            sysbus_connect_irq(SYS_BUS_DEVICE(gpio), i,
                               qdev_get_gpio_in(gic, R5_RP1_GPIO_IRQ + i));
        }
    }

    for (i = 0; i < 2; i++) {
        DeviceState *pwm = qdev_new(TYPE_RP1_PWM);

        sysbus_realize_and_unref(SYS_BUS_DEVICE(pwm), &error_fatal);
        sysbus_mmio_map(SYS_BUS_DEVICE(pwm), 0, R5_RP1_PWM_BASE(i));
    }

    {
        DeviceState *adc = qdev_new(TYPE_RP1_ADC);

        sysbus_realize_and_unref(SYS_BUS_DEVICE(adc), &error_fatal);
        sysbus_mmio_map(SYS_BUS_DEVICE(adc), 0, R5_RP1_ADC_BASE);
    }

    for (i = 0; i < 9; i++) {
        DeviceState *spi = qdev_new(TYPE_RP1_SPI);

        sysbus_realize_and_unref(SYS_BUS_DEVICE(spi), &error_fatal);
        sysbus_mmio_map(SYS_BUS_DEVICE(spi), 0, R5_RP1_SPI_BASE(i));
    }

    {
        DeviceState *sdhci = qdev_new(TYPE_SYSBUS_SDHCI);
        DriveInfo *di = drive_get(IF_SD, 0, 0);
        BlockBackend *blk = di ? blk_by_legacy_dinfo(di) : NULL;
        DeviceState *card;

        sd_blk = blk;

        qdev_prop_set_uint8(sdhci, "sd-spec-version", 3);
        qdev_prop_set_uint64(sdhci, "capareg", 0x0521C8B4ULL);
        sysbus_realize_and_unref(SYS_BUS_DEVICE(sdhci), &error_fatal);
        sysbus_mmio_map(SYS_BUS_DEVICE(sdhci), 0, R5_SDHCI_BASE);
        sysbus_connect_irq(SYS_BUS_DEVICE(sdhci), 0,
                           qdev_get_gpio_in(gic, R5_SDHCI_IRQ));
        DeviceState *cfg = qdev_new(TYPE_BCM2712_SDHCI_CFG);
        DeviceState *pinctrl = qdev_new(TYPE_BCM2712_PINCTRL);

        sysbus_realize_and_unref(SYS_BUS_DEVICE(cfg), &error_fatal);
        sysbus_mmio_map(SYS_BUS_DEVICE(cfg), 0, R5_SDHCI_CFG_BASE);
        sysbus_realize_and_unref(SYS_BUS_DEVICE(pinctrl), &error_fatal);
        sysbus_mmio_map(SYS_BUS_DEVICE(pinctrl), 0, R5_PINCTRL_BASE);
        card = qdev_new(TYPE_SD_CARD);
        qdev_prop_set_drive_err(card, "drive", blk, &error_fatal);
        qdev_realize_and_unref(card, qdev_get_child_bus(sdhci, "sd-bus"),
                               &error_fatal);
    }

    s->bootinfo.ram_size = MIN((uint64_t)machine->ram_size, R5_LOW_RAM_MAX);
    s->bootinfo.board_id = -1;
    s->bootinfo.loader_start = R5_RAM_BASE;
    s->bootinfo.psci_conduit = QEMU_PSCI_CONDUIT_SMC;
    s->bootinfo.modify_dtb = raspi5_modify_dtb;
    s->bootinfo.get_dtb = raspi5_get_dtb;
    if (!machine->kernel_filename && sd_blk) {
        sd_boot = raspi5_boot_from_sd(machine, sd_blk);
        if (!sd_boot) {
            exit(1);
        }
    }
    arm_load_kernel(ARM_CPU(first_cpu), machine, &s->bootinfo);
    if (sd_boot) {
        unlink(machine->kernel_filename);
        if (machine->initrd_filename) {
            unlink(machine->initrd_filename);
        }
    }
}

static void raspi5_class_init(ObjectClass *oc, const void *data)
{
    MachineClass *mc = MACHINE_CLASS(oc);

    mc->desc = "Raspberry Pi 5 (BCM2712) minimal QEMU machine";
    mc->init = raspi5_init;
    mc->max_cpus = 4;
    mc->min_cpus = 1;
    mc->default_cpus = 4;
    mc->default_ram_size = 1024 * MiB;
    mc->default_ram_id = "raspi5.ram";
    mc->default_cpu_type = ARM_CPU_TYPE_NAME("cortex-a76");
    mc->default_nic = "cadence_gem";
    mc->auto_create_sdcard = true;
}

static const TypeInfo raspi5_machine_types[] = {
    {
        .name = TYPE_RASPI5_MACHINE,
        .parent = TYPE_MACHINE,
        .instance_size = sizeof(Raspi5MachineState),
        .class_init = raspi5_class_init,
        .interfaces = (const InterfaceInfo[]) {
            { TYPE_TARGET_AARCH64_MACHINE },
            { }
        },
    },
};

DEFINE_TYPES(raspi5_machine_types)
