/*
 * Wolfson WM8960 audio codec (I2C control port) model
 *
 * The Linux wm8960 driver only writes registers (7-bit address + 9-bit
 * value over two I2C bytes) and resets the device by writing 0 to the
 * software reset register. Reads are NACKed, matching the real chip's
 * write-only 2-wire control interface.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef HW_ARM_WM8960_H
#define HW_ARM_WM8960_H

#include "hw/i2c/i2c.h"
#include "qom/object.h"

#define TYPE_WM8960 "wm8960"
OBJECT_DECLARE_SIMPLE_TYPE(Wm8960State, WM8960)

struct Wm8960State {
    I2CSlave parent_obj;
    uint16_t regs[64];
    uint8_t first;
    uint8_t byte_idx;
};

uint16_t wm8960_get_reg(Wm8960State *s, unsigned int reg);

#endif
