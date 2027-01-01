/*
 * MediaTek MT7981 eFuse / ROTPK block
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "qemu/units.h"
#include "hw/core/qdev-properties.h"
#include "hw/arm/mt7981-efuse.h"

static const uint8_t rotpk_hash[32] = {
    0x32, 0x76, 0x3a, 0x9e, 0xa5, 0x02, 0x94, 0x06,
    0x45, 0xa4, 0x12, 0xc2, 0xc2, 0x8d, 0xe2, 0x27,
    0x50, 0x3e, 0x6f, 0x2d, 0x71, 0x9a, 0x94, 0x6b,
    0x2a, 0x60, 0x07, 0x26, 0xdf, 0xc2, 0xb1, 0xc0,
};

static uint64_t mt7981_efuse_read(void *opaque, hwaddr addr, unsigned size)
{
    Mt7981EfuseState *s = opaque;

    if (addr == 0) {
        return s->fused ? 1u : 0u;
    }
    if (addr >= 4 && addr < 4 + sizeof(rotpk_hash)) {
        hwaddr off = addr - 4;
        if ((off & 3) == 0 && off + 4 <= sizeof(rotpk_hash)) {
            return (uint32_t)rotpk_hash[off] |
                   ((uint32_t)rotpk_hash[off + 1] << 8) |
                   ((uint32_t)rotpk_hash[off + 2] << 16) |
                   ((uint32_t)rotpk_hash[off + 3] << 24);
        }
        return 0;
    }
    if (addr + size <= sizeof(s->regs)) {
        return s->regs[addr / 4];
    }
    return 0;
}

static void mt7981_efuse_write(void *opaque, hwaddr addr, uint64_t val,
                               unsigned size)
{
    Mt7981EfuseState *s = opaque;

    if (addr + size <= sizeof(s->regs)) {
        s->regs[addr / 4] = (uint32_t)val;
    }
}

static const MemoryRegionOps mt7981_efuse_ops = {
    .read = mt7981_efuse_read,
    .write = mt7981_efuse_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 4,
};

static void mt7981_efuse_realize(DeviceState *dev, Error **errp)
{
    Mt7981EfuseState *s = MT7981_EFUSE(dev);

    memory_region_init_io(&s->mmio, OBJECT(s), &mt7981_efuse_ops, s,
                          "mt7981-efuse", 0x1000);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->mmio);
}

static const Property mt7981_efuse_props[] = {
    DEFINE_PROP_BOOL("fused", Mt7981EfuseState, fused, false),
};

static void mt7981_efuse_class_init(ObjectClass *oc, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(oc);

    dc->realize = mt7981_efuse_realize;
    dc->desc = "MediaTek MT7981 eFuse/ROTPK block";
    device_class_set_props(dc, mt7981_efuse_props);
}

static const TypeInfo mt7981_efuse_info = {
    .name = TYPE_MT7981_EFUSE,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(Mt7981EfuseState),
    .class_init = mt7981_efuse_class_init,
};

static void mt7981_efuse_register_types(void)
{
    type_register_static(&mt7981_efuse_info);
}

type_init(mt7981_efuse_register_types)
