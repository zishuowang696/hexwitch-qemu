/*
 * Broadcom BCM2712 BRCMSTB GPIO model
 *
 * Models the two UPG GIO banks (8 32-bit registers per bank) used by the
 * Linux gpio-brcmstb driver.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "hw/core/irq.h"
#include "hw/arm/bcm2712-gpio.h"

static uint64_t bcm2712_gpio_read(void *opaque, hwaddr addr, unsigned size)
{
    Bcm2712GpioState *s = opaque;

    if (addr + size > sizeof(s->regs)) {
        return 0;
    }
    switch (addr & 3) {
    case 0:
        return s->regs[addr / 4];
    default:
        return (s->regs[addr / 4] >> (8 * (addr & 3))) &
               ((1u << (size * 8)) - 1);
    }
}

static void bcm2712_gpio_write(void *opaque, hwaddr addr, uint64_t val,
                               unsigned size)
{
    Bcm2712GpioState *s = opaque;

    if (addr + size > sizeof(s->regs)) {
        return;
    }
    if (addr & 3) {
        return;
    }
    s->regs[addr / 4] = (uint32_t)val;
}

static const MemoryRegionOps bcm2712_gpio_ops = {
    .read = bcm2712_gpio_read,
    .write = bcm2712_gpio_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 4,
};

static void bcm2712_gpio_realize(DeviceState *dev, Error **errp)
{
    Bcm2712GpioState *s = BCM2712_GPIO(dev);

    memset(s->regs, 0, sizeof(s->regs));
    memory_region_init_io(&s->mmio, OBJECT(s), &bcm2712_gpio_ops, s,
                          "bcm2712-gpio", sizeof(s->regs));
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->mmio);
    sysbus_init_irq(SYS_BUS_DEVICE(s), &s->irq);
}

static void bcm2712_gpio_class_init(ObjectClass *oc, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(oc);

    dc->realize = bcm2712_gpio_realize;
    dc->desc = "Broadcom BCM2712 BRCMSTB GPIO";
}

static const TypeInfo bcm2712_gpio_info = {
    .name = TYPE_BCM2712_GPIO,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(Bcm2712GpioState),
    .class_init = bcm2712_gpio_class_init,
};

static void bcm2712_gpio_register_types(void)
{
    type_register_static(&bcm2712_gpio_info);
}

type_init(bcm2712_gpio_register_types)
