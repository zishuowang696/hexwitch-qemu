/*
 * Broadcom BCM2712 BRCMSTB GPIO model
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef HW_ARM_BCM2712_GPIO_H
#define HW_ARM_BCM2712_GPIO_H

#include "hw/core/sysbus.h"
#include "qom/object.h"

#define TYPE_BCM2712_GPIO "bcm2712-gpio"
OBJECT_DECLARE_SIMPLE_TYPE(Bcm2712GpioState, BCM2712_GPIO)

struct Bcm2712GpioState {
    SysBusDevice parent_obj;
    MemoryRegion mmio;
    qemu_irq irq;
    uint32_t regs[16];
};

#endif
