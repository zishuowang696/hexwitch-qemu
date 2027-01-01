/*
 * MediaTek MT7981 DMA channel helper
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef HW_ARM_MT7981_DMA_H
#define HW_ARM_MT7981_DMA_H

#include <stdbool.h>
#include <stdint.h>
#include "system/memory.h"

typedef struct Mt7981DmaChannel {
    uint64_t addr;
    uint32_t len;
    uint8_t *buf;
    bool to_guest;
    bool active;
    MemTxResult result;
} Mt7981DmaChannel;

void mt7981_dma_channel_reset(Mt7981DmaChannel *ch);
void mt7981_dma_channel_start(Mt7981DmaChannel *ch, uint64_t addr,
                              uint32_t len, uint8_t *buf, bool to_guest);
bool mt7981_dma_channel_run(Mt7981DmaChannel *ch);

#endif
