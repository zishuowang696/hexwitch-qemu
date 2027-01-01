/*
 * MediaTek MT7981 NFI NAND DMA/ECC core
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "qemu/units.h"
#include "qemu/bswap.h"
#include <zlib.h>
#include "qemu/log.h"
#include "qemu/error-report.h"
#define nfi_dbg(...) error_report(__VA_ARGS__)
#include "hw/core/irq.h"
#include "hw/arm/mt7981-nfi.h"

#define NFI_CNFG              0x000
#define NFI_PAGEFMT           0x004
#define NFI_CON               0x008
#define NFI_INTR_EN           0x010
#define NFI_INTR_STA          0x014
#define NFI_CMD               0x020
#define NFI_STRDATA           0x040
#define NFI_STA               0x060
#define NFI_FIFOSTA           0x064
#define NFI_ADDRCNTR          0x070
#define NFI_STRADDR           0x080
#define NFI_BYTELEN           0x084
#define NFI_FDM0L             0x0a0
#define NFI_DEBUG_CON1        0x220
#define NFI_MASTERSTA         0x224

#define CNFG_DMA_MODE         BIT(0)

#define CON_BWR               BIT(9)
#define CON_BRD               BIT(8)
#define CON_NFI_RST           BIT(1)
#define CON_FIFO_FLUSH        BIT(0)

#define NFI_IRQ_INTR_EN       BIT(31)
#define NFI_IRQ_CUS_READ      BIT(8)
#define NFI_IRQ_CUS_PG        BIT(7)

#define NFI_STR_DATA          BIT(0)

static uint32_t nfi_reg32(Mt7981NfiState *s, hwaddr off)
{
    if (off + 4 > sizeof(s->regs)) {
        return 0;
    }
    return ldl_le_p(&s->regs[off]);
}

static void nfi_set_reg32(Mt7981NfiState *s, hwaddr off, uint32_t val)
{
    if (off + 4 <= sizeof(s->regs)) {
        stl_le_p(&s->regs[off], val);
    }
}

static void nfi_update_irq(Mt7981NfiState *s)
{
    uint32_t en = nfi_reg32(s, NFI_INTR_EN);
    uint32_t sta = nfi_reg32(s, NFI_INTR_STA);
    bool pending = (en & NFI_IRQ_INTR_EN) &&
                   (sta & en & (NFI_IRQ_CUS_READ | NFI_IRQ_CUS_PG));

    qemu_set_irq(s->irq, pending);
}

void mt7981_nfi_set_snf(Mt7981NfiState *s, Mt7981SnfState *snf)
{
    s->snf = snf;
}

static void nfi_dma_complete(void *opaque)
{
    Mt7981NfiState *s = opaque;
    uint32_t intr = nfi_reg32(s, NFI_INTR_STA);
    uint32_t sectors = MT7981_NAND_PAGE / 1024;

    if (!mt7981_dma_channel_run(&s->dma)) {
        s->ecc_error = true;
    }
    s->dma_pending = false;

    if (s->dma_to_guest) {
        nfi_set_reg32(s, NFI_BYTELEN, sectors << 12);
        intr |= NFI_IRQ_CUS_READ;
    } else {
        nfi_set_reg32(s, NFI_ADDRCNTR, sectors << 12);
        mt7981_snf_set_program_data(s->snf, s->page_buf);
        intr |= NFI_IRQ_CUS_PG;
    }
    mt7981_snf_set_dma_status(s->snf, s->dma_to_guest, s->ecc_error);
    nfi_set_reg32(s, NFI_INTR_STA, intr);
    nfi_update_irq(s);
}

static void nfi_start_dma(Mt7981NfiState *s, bool to_guest)
{
    uint64_t addr = nfi_reg32(s, NFI_STRADDR);

    if (timer_pending(s->dma_timer)) {
        timer_del(s->dma_timer);
    }
    mt7981_dma_channel_reset(&s->dma);
    s->ecc_error = false;
    s->dma_to_guest = to_guest;
    mt7981_snf_clear_dma_status(s->snf);

    if (to_guest) {
        error_report("nfi_dbg2: start_dma page=%u valid=%d addr=%llx", s->snf->current_page, (int)s->snf->current_page_valid, (unsigned long long)addr);
        if (!mt7981_snf_read_current_page(s->snf, s->page_buf)) {
            s->ecc_error = true;
        } else {
            uint32_t stored =
                (uint32_t)s->page_buf[MT7981_NAND_PAGE + 8] |
                ((uint32_t)s->page_buf[MT7981_NAND_PAGE + 9] << 8) |
                ((uint32_t)s->page_buf[MT7981_NAND_PAGE + 10] << 16) |
                ((uint32_t)s->page_buf[MT7981_NAND_PAGE + 11] << 24);
            uint32_t actual = (uint32_t)crc32(0, s->page_buf,
                                              MT7981_NAND_PAGE);
            if (stored != actual) {
                s->ecc_error = true;
            }
        }
    }

    s->dma_pending = true;
    mt7981_dma_channel_start(&s->dma, addr, MT7981_NAND_STRIDE,
                             s->page_buf, to_guest);
    timer_mod(s->dma_timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + 1000);
}

static uint64_t mt7981_nfi_read(void *opaque, hwaddr addr, unsigned size)
{
    Mt7981NfiState *s = opaque;
    uint64_t ret = 0;

    if (addr == NFI_MASTERSTA) {
        return s->dma_pending ? 1 : 0;
    }
    if (addr == NFI_STA || addr == NFI_FIFOSTA) {
        return 0;
    }
    for (unsigned i = 0; i < size; i++) {
        if (addr + i < sizeof(s->regs)) {
            ret |= ((uint64_t)s->regs[addr + i]) << (8 * i);
        }
    }
    return ret;
}

static void mt7981_nfi_write(void *opaque, hwaddr addr, uint64_t val,
                             unsigned size)
{
    Mt7981NfiState *s = opaque;

    if (addr + size > sizeof(s->regs)) {
        return;
    }
    for (unsigned i = 0; i < size; i++) {
        s->regs[addr + i] = (uint8_t)(val >> (8 * i));
    }

    if (addr == NFI_CON) {
        uint32_t v = nfi_reg32(s, NFI_CON);
        if (v & (CON_NFI_RST | CON_FIFO_FLUSH)) {
            if (timer_pending(s->dma_timer)) {
                timer_del(s->dma_timer);
            }
            mt7981_dma_channel_reset(&s->dma);
            s->dma_pending = false;
            v &= ~(CON_NFI_RST | CON_FIFO_FLUSH);
            nfi_set_reg32(s, NFI_CON, v);
        }
    } else if (addr == NFI_STRDATA) {
        uint32_t v = nfi_reg32(s, NFI_STRDATA);
        uint32_t con = nfi_reg32(s, NFI_CON);
        uint32_t cnfg = nfi_reg32(s, NFI_CNFG);

        if ((v & NFI_STR_DATA) && (cnfg & CNFG_DMA_MODE)) {
            if (con & CON_BWR) {
                nfi_start_dma(s, false);
            } else if (con & CON_BRD) {
                nfi_start_dma(s, true);
            }
        }
    } else if (addr == NFI_INTR_EN) {
        nfi_update_irq(s);
    } else if (addr == NFI_INTR_STA) {
        uint32_t sta = nfi_reg32(s, NFI_INTR_STA);
        nfi_set_reg32(s, NFI_INTR_STA, sta & ~(uint32_t)val);
        nfi_update_irq(s);
    }
}

static const MemoryRegionOps mt7981_nfi_ops = {
    .read = mt7981_nfi_read,
    .write = mt7981_nfi_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 4,
};

static void mt7981_nfi_realize(DeviceState *dev, Error **errp)
{
    Mt7981NfiState *s = MT7981_NFI(dev);

    s->dma_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, nfi_dma_complete, s);
    memory_region_init_io(&s->mmio, OBJECT(s), &mt7981_nfi_ops, s,
                          "mt7981-nfi", MT7981_NFI_REG_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->mmio);
    sysbus_init_irq(SYS_BUS_DEVICE(s), &s->irq);
}

static void mt7981_nfi_class_init(ObjectClass *oc, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(oc);

    dc->realize = mt7981_nfi_realize;
    dc->desc = "MediaTek MT7981 NFI NAND DMA/ECC core";
}

static const TypeInfo mt7981_nfi_info = {
    .name = TYPE_MT7981_NFI,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(Mt7981NfiState),
    .class_init = mt7981_nfi_class_init,
};

static void mt7981_nfi_register_types(void)
{
    type_register_static(&mt7981_nfi_info);
}

type_init(mt7981_nfi_register_types)
