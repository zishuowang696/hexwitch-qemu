/*
 * BCM2712 pinctrl stub
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef HW_ARM_BCM2712_PINCTRL_H
#define HW_ARM_BCM2712_PINCTRL_H

#include "hw/core/sysbus.h"
#include "hw/core/qdev.h"
#include "qom/object.h"

#define TYPE_BCM2712_PINCTRL "bcm2712-pinctrl"
OBJECT_DECLARE_SIMPLE_TYPE(Bcm2712PinctrlState, BCM2712_PINCTRL)

struct Bcm2712PinctrlState {
    SysBusDevice parent_obj;
    MemoryRegion mmio;
};

#endif
