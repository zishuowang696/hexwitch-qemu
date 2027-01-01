/*
 * MediaTek MT7981/MT7988 PCIe host stub
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "qemu/units.h"
#include "hw/arm/mt7981-pcie.h"

static uint64_t mt7981_pcie_read(void *opaque, hwaddr addr, unsigned size)
{
    Mt7981PcieState *s = opaque;

    if (addr == 0x154) {
        return 0x100; /* PORT_LINKUP */
    }
    if (addr == 0x150) {
        return 0x14u << 24; /* LTSSM L2_IDLE */
    }
    if (addr >= 0x1000 && addr < 0x2000) {
        return 0xffffffffu; /* config space: no endpoint */
    }
    if (addr + size <= sizeof(s->regs)) {
        return s->regs[addr / 4];
    }
    return 0;
}

static void mt7981_pcie_write(void *opaque, hwaddr addr, uint64_t val,
                              unsigned size)
{
    Mt7981PcieState *s = opaque;

    if (addr + size <= sizeof(s->regs)) {
        s->regs[addr / 4] = (uint32_t)val;
    }
}

static const MemoryRegionOps mt7981_pcie_ops = {
    .read = mt7981_pcie_read,
    .write = mt7981_pcie_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 4,
};

static void mt7981_pcie_realize(DeviceState *dev, Error **errp)
{
    Mt7981PcieState *s = MT7981_PCIE(dev);

    memory_region_init_io(&s->mmio, OBJECT(s), &mt7981_pcie_ops, s,
                          "mt7981-pcie", 0x2000);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->mmio);
}

static void mt7981_pcie_class_init(ObjectClass *oc, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(oc);

    dc->realize = mt7981_pcie_realize;
    dc->desc = "MediaTek MT7981/MT7988 PCIe host stub";
}

static const TypeInfo mt7981_pcie_info = {
    .name = TYPE_MT7981_PCIE,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(Mt7981PcieState),
    .class_init = mt7981_pcie_class_init,
};

static void mt7981_pcie_register_types(void)
{
    type_register_static(&mt7981_pcie_info);
}

type_init(mt7981_pcie_register_types)
