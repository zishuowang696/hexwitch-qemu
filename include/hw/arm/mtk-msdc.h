/*
 * MediaTek MTK MSDC eMMC/SD controller
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef HW_ARM_MTK_MSDC_H
#define HW_ARM_MTK_MSDC_H

#include "hw/core/sysbus.h"
#include "hw/core/qdev.h"
#include "hw/sd/sd.h"
#include "qom/object.h"

#define TYPE_MTK_MSDC "mtk-msdc"
#define TYPE_MTK_MSDC_BUS "mtk-msdc-bus"
OBJECT_DECLARE_SIMPLE_TYPE(MtkMsdcState, MTK_MSDC)

struct MtkMsdcState {
    SysBusDevice parent_obj;
    MemoryRegion mmio;
    SDBus sdbus;
    qemu_irq irq;
    uint32_t regs[0x1000 / 4];
    bool data_pending;
    bool data_write;
    uint32_t data_blksz;
    uint32_t data_blocks;
    uint8_t pio_buf[128];
    uint32_t pio_pos;
    uint32_t pio_len;
    uint32_t pio_rem;
    uint32_t pio_total;
    uint32_t pio_sent;
};

#endif
