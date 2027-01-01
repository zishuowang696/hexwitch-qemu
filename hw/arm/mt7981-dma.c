/*
 * MediaTek MT7981 DMA channel helper
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "hw/arm/mt7981-dma.h"
#include "system/address-spaces.h"

void mt7981_dma_channel_reset(Mt7981DmaChannel *ch)
{
    ch->addr = 0;
    ch->len = 0;
    ch->buf = NULL;
    ch->to_guest = false;
    ch->active = false;
    ch->result = MEMTX_OK;
}

void mt7981_dma_channel_start(Mt7981DmaChannel *ch, uint64_t addr,
                              uint32_t len, uint8_t *buf, bool to_guest)
{
    ch->addr = addr;
    ch->len = len;
    ch->buf = buf;
    ch->to_guest = to_guest;
    ch->result = MEMTX_OK;
    ch->active = len != 0 && buf != NULL;
}

bool mt7981_dma_channel_run(Mt7981DmaChannel *ch)
{
    if (!ch->active) {
        return ch->result == MEMTX_OK;
    }
    if (ch->to_guest) {
        ch->result = address_space_write(&address_space_memory, ch->addr,
                                         MEMTXATTRS_UNSPECIFIED,
                                         ch->buf, ch->len);
    } else {
        ch->result = address_space_read(&address_space_memory, ch->addr,
                                        MEMTXATTRS_UNSPECIFIED,
                                        ch->buf, ch->len);
    }
    ch->active = false;
    return ch->result == MEMTX_OK;
}
