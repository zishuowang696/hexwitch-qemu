/*
 * MT7981 SPIM SPI controller (SPI-NAND / SPI-NOR master)
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef HW_ARM_MT7981_SPIM_H
#define HW_ARM_MT7981_SPIM_H

#include "hw/core/sysbus.h"
#include "hw/core/qdev.h"
#include "qom/object.h"
#include "hw/arm/mt7981-flash.h"
#include "hw/arm/mt7981-dma.h"
#include "qemu/timer.h"

#define TYPE_MT7981_SPIM "mt7981-spim"
OBJECT_DECLARE_SIMPLE_TYPE(Mt7981SpimState, MT7981_SPIM)

struct Mt7981SpimState {
    SysBusDevice parent_obj;
    MemoryRegion mmio;
    qemu_irq irq;
    bool is_nor;
    bool is_mt7988;
    uint32_t regs[0x100 / 4];
    uint32_t status1;
    uint8_t spi_cfg;
    uint8_t spi_cache[MT7981_NAND_STRIDE];
    uint8_t tx_buf[8192];
    uint8_t rx_buf[8192];
    uint32_t pending_rx_len;
    Mt7981DmaChannel tx_dma;
    Mt7981DmaChannel rx_dma;
    QEMUTimer *dma_timer;
    Mt7981Nand *nand;
    Mt7981Nor *nor;
};

void mt7981_spim_set_nand(Mt7981SpimState *s, Mt7981Nand *nand);
void mt7981_spim_set_nor(Mt7981SpimState *s, Mt7981Nor *nor);

#endif
