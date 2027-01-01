/*
 * Broadcom BCM2712 RNG200 model
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef HW_ARM_BCM2712_RNG_H
#define HW_ARM_BCM2712_RNG_H

#include "hw/core/sysbus.h"
#include "qom/object.h"

#define TYPE_BCM2712_RNG "bcm2712-rng"
OBJECT_DECLARE_SIMPLE_TYPE(Bcm2712RngState, BCM2712_RNG)

struct Bcm2712RngState {
    SysBusDevice parent_obj;
    MemoryRegion mmio;
    uint32_t ctrl;
    uint32_t total_bits;
    uint32_t fifo_count;
    uint32_t threshold;
    uint32_t int_status;
    uint32_t int_enable;
    uint32_t rng_state;
};

#endif
