/*
 * BCM2712 pinctrl stub
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "hw/arm/bcm2712-pinctrl.h"

static uint64_t bcm2712_pinctrl_read(void *opaque, hwaddr addr, unsigned size)
{
    return 0;
}

static void bcm2712_pinctrl_write(void *opaque, hwaddr addr, uint64_t val,
                                  unsigned size)
{
}

static const MemoryRegionOps bcm2712_pinctrl_ops = {
    .read = bcm2712_pinctrl_read,
    .write = bcm2712_pinctrl_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 4,
};

static void bcm2712_pinctrl_realize(DeviceState *dev, Error **errp)
{
    Bcm2712PinctrlState *s = BCM2712_PINCTRL(dev);

    memory_region_init_io(&s->mmio, OBJECT(s), &bcm2712_pinctrl_ops, s,
                          "bcm2712-pinctrl", 0x1000);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->mmio);
}

static void bcm2712_pinctrl_class_init(ObjectClass *oc, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(oc);

    dc->realize = bcm2712_pinctrl_realize;
    dc->desc = "Broadcom BCM2712 pinctrl stub";
}

static const TypeInfo bcm2712_pinctrl_info = {
    .name = TYPE_BCM2712_PINCTRL,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(Bcm2712PinctrlState),
    .class_init = bcm2712_pinctrl_class_init,
};

static void bcm2712_pinctrl_register_types(void)
{
    type_register_static(&bcm2712_pinctrl_info);
}

type_init(bcm2712_pinctrl_register_types)
