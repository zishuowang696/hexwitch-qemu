/*
 * Broadcom BCM2712 PM / watchdog model
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef HW_ARM_BCM2712_PM_H
#define HW_ARM_BCM2712_PM_H

#include "hw/core/sysbus.h"
#include "qom/object.h"

#define TYPE_BCM2712_PM "bcm2712-pm"
OBJECT_DECLARE_SIMPLE_TYPE(Bcm2712PmState, BCM2712_PM)

struct Bcm2712PmState {
    SysBusDevice parent_obj;
    MemoryRegion mmio;
    uint32_t regs[0x604 / 4];
};

#endif
