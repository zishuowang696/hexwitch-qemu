/*
 * MediaTek MT7981 I2C controller model
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef HW_ARM_MT7981_I2C_H
#define HW_ARM_MT7981_I2C_H

#include "hw/core/sysbus.h"
#include "hw/core/qdev.h"
#include "hw/core/irq.h"
#include "hw/i2c/i2c.h"
#include "qom/object.h"

#define TYPE_MT7981_I2C "mt7981-i2c"
OBJECT_DECLARE_SIMPLE_TYPE(Mt7981I2cState, MT7981_I2C)

struct Mt7981I2cState {
    SysBusDevice parent_obj;
    MemoryRegion main_mmio;
    MemoryRegion dma_mmio;
    qemu_irq irq;
    I2CBus *bus;
    uint8_t main_regs[0x1000];
    uint8_t dma_regs[0x80];
    uint16_t status;
};

I2CBus *mt7981_i2c_get_bus(Mt7981I2cState *s);

#endif
