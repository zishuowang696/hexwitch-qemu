/*
 * MediaTek MT7981 NFI NAND DMA/ECC core
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef HW_ARM_MT7981_NFI_H
#define HW_ARM_MT7981_NFI_H

#include "hw/core/sysbus.h"
#include "hw/core/qdev.h"
#include "qom/object.h"
#include "hw/arm/mt7981-flash.h"
#include "hw/arm/mt7981-dma.h"
#include "hw/arm/mt7981-snf.h"
#include "qemu/timer.h"

#define TYPE_MT7981_NFI "mt7981-nfi"
OBJECT_DECLARE_SIMPLE_TYPE(Mt7981NfiState, MT7981_NFI)

#define MT7981_NFI_REG_SIZE 0x500

struct Mt7981NfiState {
    SysBusDevice parent_obj;
    MemoryRegion mmio;
    uint8_t regs[MT7981_NFI_REG_SIZE];
    uint8_t page_buf[MT7981_NAND_STRIDE];
    Mt7981SnfState *snf;
    bool ecc_error;
    Mt7981DmaChannel dma;
    QEMUTimer *dma_timer;
    bool dma_pending;
    bool dma_to_guest;
    qemu_irq irq;
};

void mt7981_nfi_set_snf(Mt7981NfiState *s, Mt7981SnfState *snf);

#endif
