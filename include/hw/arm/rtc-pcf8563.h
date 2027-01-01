/*
 * NXP PCF8563 I2C RTC model
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef HW_ARM_RTC_PCF8563_H
#define HW_ARM_RTC_PCF8563_H

#include "hw/i2c/i2c.h"
#include "qom/object.h"

#define TYPE_PCF8563 "pcf8563"
OBJECT_DECLARE_SIMPLE_TYPE(Pcf8563State, PCF8563)

struct Pcf8563State {
    I2CSlave parent_obj;
    uint8_t regs[16];
    uint8_t ptr;
    bool have_ptr;
};

#endif
