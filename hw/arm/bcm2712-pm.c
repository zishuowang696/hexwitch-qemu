/*
 * Broadcom BCM2712 PM / watchdog model
 *
 * Implements the PM register block used by bcm2835-pm + bcm2835-wdt.
 * Poweroff through partition 63 (the normal RPi firmware halt request) is
 * forwarded to QEMU shutdown.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "system/runstate.h"
#include "hw/arm/bcm2712-pm.h"

#define PM_RSTC         0x1c
#define PM_RSTS         0x20
#define PM_WDOG         0x24
#define PM_PASSWORD     0x5a000000u
#define PM_RSTC_WRCFG_FULL_RESET 0x20u

static uint64_t bcm2712_pm_read(void *opaque, hwaddr addr, unsigned size)
{
    Bcm2712PmState *s = opaque;

    if (addr + size > sizeof(s->regs)) {
        return 0;
    }
    if ((addr & 3) == 0) {
        return s->regs[addr / 4];
    }
    return (s->regs[addr / 4] >> (8 * (addr & 3))) &
           ((1ULL << (size * 8)) - 1);
}

static void bcm2712_pm_write(void *opaque, hwaddr addr, uint64_t val,
                             unsigned size)
{
    Bcm2712PmState *s = opaque;
    uint32_t old;

    if (addr + size > sizeof(s->regs) || (addr & 3)) {
        return;
    }
    old = s->regs[addr / 4];
    s->regs[addr / 4] = (uint32_t)val;

    if (addr == PM_RSTC && ((uint32_t)val & PM_RSTC_WRCFG_FULL_RESET)) {
        uint32_t rsts = s->regs[PM_RSTS / 4];

        if ((rsts & 0x555) == 0x555) {
            qemu_system_shutdown_request(SHUTDOWN_CAUSE_GUEST_SHUTDOWN);
        }
    }
    (void)old;
}

static const MemoryRegionOps bcm2712_pm_ops = {
    .read = bcm2712_pm_read,
    .write = bcm2712_pm_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 4,
};

static void bcm2712_pm_realize(DeviceState *dev, Error **errp)
{
    Bcm2712PmState *s = BCM2712_PM(dev);

    memset(s->regs, 0, sizeof(s->regs));
    memory_region_init_io(&s->mmio, OBJECT(s), &bcm2712_pm_ops, s,
                          "bcm2712-pm", sizeof(s->regs));
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->mmio);
}

static void bcm2712_pm_class_init(ObjectClass *oc, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(oc);

    dc->realize = bcm2712_pm_realize;
    dc->desc = "Broadcom BCM2712 PM / watchdog";
}

static const TypeInfo bcm2712_pm_info = {
    .name = TYPE_BCM2712_PM,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(Bcm2712PmState),
    .class_init = bcm2712_pm_class_init,
};

static void bcm2712_pm_register_types(void)
{
    type_register_static(&bcm2712_pm_info);
}

type_init(bcm2712_pm_register_types)
