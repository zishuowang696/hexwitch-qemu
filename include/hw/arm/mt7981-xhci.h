/*
 * MediaTek MT7981 xHCI IPPC register stub
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef HW_ARM_MT7981_XHCI_H
#define HW_ARM_MT7981_XHCI_H

#include "hw/core/sysbus.h"
#include "hw/core/qdev.h"
#include "qom/object.h"

#define TYPE_MT7981_XHCI "mt7981-xhci-ippc"
OBJECT_DECLARE_SIMPLE_TYPE(Mt7981XhciState, MT7981_XHCI)

struct Mt7981XhciState {
    SysBusDevice parent_obj;
    MemoryRegion mmio;
    uint32_t regs[0x100 / 4];
};

#endif
