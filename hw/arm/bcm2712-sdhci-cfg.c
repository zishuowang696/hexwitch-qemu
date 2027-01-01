/*
 * BCM2712 SDHCI config stub
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "hw/arm/bcm2712-sdhci-cfg.h"

static uint64_t bcm2712_sdhci_cfg_read(void *opaque, hwaddr addr,
                                       unsigned size)
{
    return 0;
}

static void bcm2712_sdhci_cfg_write(void *opaque, hwaddr addr, uint64_t val,
                                    unsigned size)
{
}

static const MemoryRegionOps bcm2712_sdhci_cfg_ops = {
    .read = bcm2712_sdhci_cfg_read,
    .write = bcm2712_sdhci_cfg_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 4,
};

static void bcm2712_sdhci_cfg_realize(DeviceState *dev, Error **errp)
{
    Bcm2712SdhciCfgState *s = BCM2712_SDHCI_CFG(dev);

    memory_region_init_io(&s->mmio, OBJECT(s), &bcm2712_sdhci_cfg_ops, s,
                          "bcm2712-sdhci-cfg", 0x200);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->mmio);
}

static void bcm2712_sdhci_cfg_class_init(ObjectClass *oc, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(oc);

    dc->realize = bcm2712_sdhci_cfg_realize;
    dc->desc = "Broadcom BCM2712 SDHCI configuration stub";
}

static const TypeInfo bcm2712_sdhci_cfg_info = {
    .name = TYPE_BCM2712_SDHCI_CFG,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(Bcm2712SdhciCfgState),
    .class_init = bcm2712_sdhci_cfg_class_init,
};

static void bcm2712_sdhci_cfg_register_types(void)
{
    type_register_static(&bcm2712_sdhci_cfg_info);
}

type_init(bcm2712_sdhci_cfg_register_types)
