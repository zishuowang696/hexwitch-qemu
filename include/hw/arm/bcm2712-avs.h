/*
 * Broadcom BCM2712 AVS monitor / thermal sensor model
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef HW_ARM_BCM2712_AVS_H
#define HW_ARM_BCM2712_AVS_H

#include "hw/core/sysbus.h"
#include "qom/object.h"

#define TYPE_BCM2712_AVS "bcm2712-avs"
OBJECT_DECLARE_SIMPLE_TYPE(Bcm2712AvsState, BCM2712_AVS)

struct Bcm2712AvsState {
    SysBusDevice parent_obj;
    MemoryRegion mmio;
};

#endif
