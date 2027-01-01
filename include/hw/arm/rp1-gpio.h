/*
 * RP1 GPIO/pinctrl register model
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef HW_ARM_RP1_GPIO_H
#define HW_ARM_RP1_GPIO_H

#include "hw/core/sysbus.h"
#include "hw/core/irq.h"
#include "qom/object.h"

#define TYPE_RP1_GPIO "rp1-gpio"
OBJECT_DECLARE_SIMPLE_TYPE(Rp1GpioState, RP1_GPIO)

#define RP1_GPIO_WINDOW_SIZE 0xc000
#define RP1_GPIO_BANKS       3

struct Rp1GpioState {
    SysBusDevice parent_obj;
    MemoryRegion gpio_mmio;
    MemoryRegion rio_mmio;
    MemoryRegion pads_mmio;
    uint32_t gpio_regs[RP1_GPIO_WINDOW_SIZE / 4];
    uint32_t rio_regs[RP1_GPIO_WINDOW_SIZE / 4];
    uint32_t pads_regs[RP1_GPIO_WINDOW_SIZE / 4];
    uint32_t rio_out[RP1_GPIO_BANKS];
    uint32_t rio_oe[RP1_GPIO_BANKS];
    qemu_irq irq[RP1_GPIO_BANKS];
};

#endif
