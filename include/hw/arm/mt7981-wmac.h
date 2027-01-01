/*
 * MediaTek MT7981 WMAC / mt7915 MCU model
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef HW_ARM_MT7981_WMAC_H
#define HW_ARM_MT7981_WMAC_H

#include "hw/core/sysbus.h"
#include "hw/core/qdev.h"
#include "qom/object.h"

#define TYPE_MT7981_WMAC "mt7981-wmac"
OBJECT_DECLARE_SIMPLE_TYPE(Mt7981WmacState, MT7981_WMAC)

struct Mt7981WmacState {
    SysBusDevice parent_obj;
    MemoryRegion mmio;
    qemu_irq irq;
    GHashTable *regs;
    uint32_t int_pending;
    uint32_t int_mask;
    uint32_t fw_state;
    uint32_t tx_tail[3];
    uint32_t rx_tail;
};

#endif
