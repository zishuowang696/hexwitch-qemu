/*
 * MediaTek MT7981 SNFI/SNF serial NAND MAC
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef HW_ARM_MT7981_SNF_H
#define HW_ARM_MT7981_SNF_H

#include "hw/core/sysbus.h"
#include "hw/core/qdev.h"
#include "qom/object.h"
#include "hw/arm/mt7981-flash.h"

#define TYPE_MT7981_SNF "mt7981-snf"
OBJECT_DECLARE_SIMPLE_TYPE(Mt7981SnfState, MT7981_SNF)

#define MT7981_SNF_REG_SIZE 0x400

struct Mt7981SnfState {
    SysBusDevice parent_obj;
    MemoryRegion mmio;
    Mt7981Nand *nand;
    uint8_t regs[MT7981_SNF_REG_SIZE];
    uint32_t current_page;
    bool current_page_valid;
    uint8_t nand_status;
    uint8_t spi_cfg;
    const uint8_t *program_data;
};

void mt7981_snf_set_nand(Mt7981SnfState *s, Mt7981Nand *nand);
void mt7981_snf_set_program_data(Mt7981SnfState *s, const uint8_t *data);
bool mt7981_snf_read_current_page(Mt7981SnfState *s, uint8_t *buf);
void mt7981_snf_clear_dma_status(Mt7981SnfState *s);
void mt7981_snf_set_dma_status(Mt7981SnfState *s, bool to_guest, bool error);

#endif
