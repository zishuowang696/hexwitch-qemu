/*
 * RP1 PWM register model
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef HW_ARM_RP1_PWM_H
#define HW_ARM_RP1_PWM_H

#include "hw/core/sysbus.h"
#include "qom/object.h"

#define TYPE_RP1_PWM "rp1-pwm"
OBJECT_DECLARE_SIMPLE_TYPE(Rp1PwmState, RP1_PWM)

#define RP1_PWM_WINDOW_SIZE 0x100

struct Rp1PwmState {
    SysBusDevice parent_obj;
    MemoryRegion mmio;
    uint32_t regs[RP1_PWM_WINDOW_SIZE / 4];
};

#endif
