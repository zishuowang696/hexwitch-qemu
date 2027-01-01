/*
 * Broadcom BCM2712 AVS monitor / thermal sensor model
 *
 * The Linux bcm2711_thermal driver reads AVS_RO_TEMP_STATUS at offset 0x200
 * from the avs-monitor syscon and converts the 10-bit code with the DT
 * coefficients.  Expose a valid idle temperature code.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "hw/arm/bcm2712-avs.h"

#define AVS_RO_TEMP_STATUS              0x200
#define AVS_RO_TEMP_STATUS_VALID_MSK    ((1u << 16) | (1u << 10))
#define AVS_RO_TEMP_STATUS_DATA_MSK     0x3ff
#define AVS_DEFAULT_TEMP_CODE           700

static uint64_t bcm2712_avs_read(void *opaque, hwaddr addr, unsigned size)
{
    if (addr == AVS_RO_TEMP_STATUS) {
        return AVS_RO_TEMP_STATUS_VALID_MSK |
               (AVS_DEFAULT_TEMP_CODE & AVS_RO_TEMP_STATUS_DATA_MSK);
    }
    return 0;
}

static void bcm2812_avs_write(void *opaque, hwaddr addr, uint64_t val,
                              unsigned size)
{
}

static const MemoryRegionOps bcm2712_avs_ops = {
    .read = bcm2712_avs_read,
    .write = bcm2812_avs_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 4,
};

static void bcm2712_avs_realize(DeviceState *dev, Error **errp)
{
    Bcm2712AvsState *s = BCM2712_AVS(dev);

    memory_region_init_io(&s->mmio, OBJECT(s), &bcm2712_avs_ops, s,
                          "bcm2712-avs", 0xf00);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->mmio);
}

static void bcm2712_avs_class_init(ObjectClass *oc, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(oc);

    dc->realize = bcm2712_avs_realize;
    dc->desc = "Broadcom BCM2712 AVS monitor / thermal sensor";
}

static const TypeInfo bcm2712_avs_info = {
    .name = TYPE_BCM2712_AVS,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(Bcm2712AvsState),
    .class_init = bcm2712_avs_class_init,
};

static void bcm2712_avs_register_types(void)
{
    type_register_static(&bcm2712_avs_info);
}

type_init(bcm2712_avs_register_types)
