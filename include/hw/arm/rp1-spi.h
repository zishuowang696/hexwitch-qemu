/*
 * RP1 SPI (Synopsys DW APB SSI) register model
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef HW_ARM_RP1_SPI_H
#define HW_ARM_RP1_SPI_H

#include "hw/core/sysbus.h"
#include "qom/object.h"

#define TYPE_RP1_SPI "rp1-spi"
OBJECT_DECLARE_SIMPLE_TYPE(Rp1SpiState, RP1_SPI)

#define RP1_SPI_WINDOW_SIZE 0x130

struct Rp1SpiState {
    SysBusDevice parent_obj;
    MemoryRegion mmio;
    uint32_t regs[RP1_SPI_WINDOW_SIZE / 4];
};

#endif
