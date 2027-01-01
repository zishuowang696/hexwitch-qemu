/*
 * MediaTek MT7981 eFuse / ROTPK block
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef HW_ARM_MT7981_EFUSE_H
#define HW_ARM_MT7981_EFUSE_H

#include "hw/core/sysbus.h"
#include "hw/core/qdev.h"
#include "qom/object.h"

#define TYPE_MT7981_EFUSE "mt7981-efuse"
OBJECT_DECLARE_SIMPLE_TYPE(Mt7981EfuseState, MT7981_EFUSE)

struct Mt7981EfuseState {
    SysBusDevice parent_obj;
    MemoryRegion mmio;
    uint32_t regs[0x1000 / 4];
    bool fused;
};

#endif
