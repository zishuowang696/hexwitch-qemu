/*
 * MediaTek MT7981/MT7988 PCIe host stub
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef HW_ARM_MT7981_PCIE_H
#define HW_ARM_MT7981_PCIE_H

#include "hw/core/sysbus.h"
#include "hw/core/qdev.h"
#include "qom/object.h"

#define TYPE_MT7981_PCIE "mt7981-pcie"
OBJECT_DECLARE_SIMPLE_TYPE(Mt7981PcieState, MT7981_PCIE)

struct Mt7981PcieState {
    SysBusDevice parent_obj;
    MemoryRegion mmio;
    uint32_t regs[0x2000 / 4];
};

#endif
