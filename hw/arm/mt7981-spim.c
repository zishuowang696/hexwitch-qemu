/*
 * MT7981 SPIM SPI controller (SPI-NAND / SPI-NOR master)
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "qemu/units.h"
#include "qemu/bswap.h"
#include "qemu/log.h"
#include "hw/core/irq.h"
#include "hw/core/qdev-properties.h"
#include "system/address-spaces.h"
#include "hw/arm/mt7981-spim.h"

#define SPIM_REG_CFG0     0x00
#define SPIM_REG_CFG1     0x04
#define SPIM_REG_TX_SRC   0x08
#define SPIM_REG_RX_DST   0x0c
#define SPIM_REG_TX_DATA  0x10
#define SPIM_REG_RX_DATA  0x14
#define SPIM_REG_CMD      0x18
#define SPIM_REG_STATUS0  0x1c
#define SPIM_REG_STATUS1  0x20
#define SPIM_REG_PAD_SEL  0x24
#define SPIM_REG_CFG2     0x28
#define SPIM_REG_CFG3     0x40

#define SPIM_CMD_ACT      0x1
#define SPIM_CMD_RST      0x4
#define SPIM_CMD_RX_DMA   0x400
#define SPIM_CMD_TX_DMA   0x800

#define SPINOR_OP_READ_ID  0x9f
#define SPINOR_OP_READ     0x03
#define SPINOR_OP_READ_FAST 0x0b
#define SPINOR_OP_RDSR     0x05
#define SPINOR_OP_WRSR     0x01
#define SPINOR_OP_WREN     0x06
#define SPINOR_OP_WRDI     0x04
#define SPINOR_OP_PP       0x02
#define SPINOR_OP_SE       0x20
#define SPINOR_OP_BE       0xd8
#define SPINOR_OP_SFDP     0x5a
#define SPINOR_SR_WIP      0x01
#define SPINOR_SR_WEL      0x02
#define SPINOR_SECTOR_SIZE 4096u
#define SPINOR_BLOCK_SIZE  (64u * 1024u)

#define SPINAND_OP_RESET       0xff
#define SPINAND_OP_GET_FEATURE 0x0f
#define SPINAND_OP_SET_FEATURE 0x1f
#define SPINAND_OP_READ_ID     0x9f
#define SPINAND_OP_LOAD_PAGE   0x13
#define SPINAND_OP_READ_CACHE  0x03
#define SPINAND_OP_READ_CACHE_FAST 0x0b
#define SPINAND_OP_READ_CACHE4 0x6b
#define SPINAND_OP_WRITE_EN    0x06
#define SPINAND_OP_PROG_LOAD   0x02
#define SPINAND_OP_PROG_LOAD_RANDOM 0x84
#define SPINAND_OP_PROG_EXEC   0x10
#define SPINAND_OP_BLOCK_ERASE 0xd8

void mt7981_spim_set_nand(Mt7981SpimState *s, Mt7981Nand *nand)
{
    s->nand = nand;
}

void mt7981_spim_set_nor(Mt7981SpimState *s, Mt7981Nor *nor)
{
    s->nor = nor;
}

static uint32_t spi_addr_be(const uint8_t *p, unsigned n)
{
    uint32_t v = 0;
    unsigned i;

    for (i = 0; i < n; i++) {
        v = (v << 8) | p[i];
    }
    return v;
}

static void spinand_exec(Mt7981SpimState *s, uint8_t op,
                         const uint8_t *tx, unsigned addr_len,
                         const uint8_t *data_out, unsigned data_len,
                         uint8_t *rx, unsigned rx_len)
{
    unsigned i;
    uint8_t *nand = s->nand->storage;
    uint32_t size = s->nand->size;

    memset(rx, 0xff, rx_len);
    switch (op) {
    case SPINAND_OP_RESET:
    case SPINAND_OP_WRITE_EN:
        break;
    case SPINAND_OP_GET_FEATURE: {
        uint8_t reg = tx[1];
        uint8_t v = (reg == 0xb0) ? s->spi_cfg : 0;
        for (i = 0; i < rx_len; i++) {
            rx[i] = v;
        }
        break;
    }
    case SPINAND_OP_SET_FEATURE:
        if (data_len > 0 && addr_len > 0 && tx[1] == 0xb0) {
            s->spi_cfg = data_out[0];
        }
        break;
    case SPINAND_OP_READ_ID: {
        static const uint8_t id_tfa[4] = { 0x00, 0xef, 0xaa, 0x21 };
        static const uint8_t id_uboot[5] = { 0xef, 0xaa, 0x21, 0x00, 0xff };
        bool full_id = rx_len >= 5 || s->is_mt7988;
        const uint8_t *id = full_id ? id_uboot : id_tfa;
        unsigned id_len = full_id ? sizeof(id_uboot) : sizeof(id_tfa);
        for (i = 0; i < rx_len; i++) {
            rx[i] = (i < id_len) ? id[i] : 0xff;
        }
        break;
    }
    case SPINAND_OP_LOAD_PAGE: {
        uint32_t page = spi_addr_be(tx + 1, addr_len ? addr_len : 3);
        uint64_t off = (uint64_t)page * MT7981_NAND_STRIDE;
        for (i = 0; i < MT7981_NAND_STRIDE; i++) {
            s->spi_cache[i] = (off + i < size) ? nand[off + i] : 0xff;
        }
        break;
    }
    case SPINAND_OP_READ_CACHE:
    case SPINAND_OP_READ_CACHE_FAST:
    case SPINAND_OP_READ_CACHE4: {
        uint32_t col = spi_addr_be(tx + 1, 2);
        for (i = 0; i < rx_len; i++) {
            uint32_t where = col + i;
            rx[i] = (where < MT7981_NAND_STRIDE) ? s->spi_cache[where] : 0xff;
        }
        break;
    }
    case SPINAND_OP_PROG_LOAD:
    case SPINAND_OP_PROG_LOAD_RANDOM: {
        uint32_t col = spi_addr_be(tx + 1, 2);
        for (i = 0; i < data_len; i++) {
            uint32_t where = col + i;
            if (where < MT7981_NAND_STRIDE) {
                s->spi_cache[where] = data_out[i];
            }
        }
        break;
    }
    case SPINAND_OP_PROG_EXEC: {
        uint32_t page = spi_addr_be(tx + 1, addr_len ? addr_len : 3);
        uint64_t off = (uint64_t)page * MT7981_NAND_STRIDE;
        if (off + MT7981_NAND_STRIDE <= size) {
            mt7981_nand_write(s->nand, off, s->spi_cache,
                              MT7981_NAND_STRIDE);
        }
        break;
    }
    case SPINAND_OP_BLOCK_ERASE: {
        uint32_t page = spi_addr_be(tx + 1, addr_len ? addr_len : 3);
        uint32_t block = page / MT7981_NAND_PAGES_PER_BLOCK;
        uint64_t off = (uint64_t)block * MT7981_NAND_PAGES_PER_BLOCK *
                       MT7981_NAND_STRIDE;
        uint64_t len = (uint64_t)MT7981_NAND_PAGES_PER_BLOCK *
                       MT7981_NAND_STRIDE;
        if (off + len <= size) {
            mt7981_nand_erase(s->nand, off, len);
        }
        break;
    }
    default:
        qemu_log_mask(LOG_UNIMP, "mt7981-spim: unknown op 0x%02x "
                      "addr_len %u data_len %u\n", op, addr_len, data_len);
        break;
    }
}

static void spinor_exec(Mt7981SpimState *s, uint8_t op,
                        const uint8_t *tx, unsigned cmd_len,
                        unsigned addr_len, const uint8_t *data_out,
                        unsigned data_len, uint8_t *rx, unsigned rx_len)
{
    unsigned i;
    uint32_t addr = 0;

    for (i = 0; i < addr_len && i < 4; i++) {
        addr = (addr << 8) | tx[cmd_len + i];
    }
    switch (op) {
    case SPINOR_OP_READ_ID:
        if (rx_len > 0) {
            rx[0] = 0xef;
        }
        if (rx_len > 1) {
            rx[1] = 0x40;
        }
        if (rx_len > 2) {
            rx[2] = 0x18;
        }
        for (i = 3; i < rx_len; i++) {
            rx[i] = 0xff;
        }
        break;
    case SPINOR_OP_RDSR:
        for (i = 0; i < rx_len; i++) {
            rx[i] = s->nor->status & ~SPINOR_SR_WIP;
        }
        break;
    case SPINOR_OP_WRSR:
        if (data_len > 0) {
            s->nor->status = (data_out[0] & ~(SPINOR_SR_WIP | SPINOR_SR_WEL)) |
                             (s->nor->status & SPINOR_SR_WEL);
        }
        break;
    case SPINOR_OP_WREN:
        s->nor->status |= SPINOR_SR_WEL;
        break;
    case SPINOR_OP_WRDI:
        s->nor->status &= ~SPINOR_SR_WEL;
        break;
    case SPINOR_OP_READ:
    case SPINOR_OP_READ_FAST:
        for (i = 0; i < rx_len; i++) {
            uint64_t off = (uint64_t)addr + i;
            rx[i] = (off < s->nor->size) ? s->nor->storage[off] : 0xff;
        }
        break;
    case SPINOR_OP_PP:
        if (!(s->nor->status & SPINOR_SR_WEL) || !data_out || !data_len ||
            addr >= s->nor->size) {
            break;
        }
        if (data_len > s->nor->size - addr) {
            data_len = s->nor->size - addr;
        }
        memcpy(s->nor->storage + addr, data_out, data_len);
        s->nor->status &= ~SPINOR_SR_WEL;
        break;
    case SPINOR_OP_SE:
        if (!(s->nor->status & SPINOR_SR_WEL) || addr >= s->nor->size) {
            break;
        }
        addr &= ~(SPINOR_SECTOR_SIZE - 1);
        memset(s->nor->storage + addr, 0xff,
               MIN(SPINOR_SECTOR_SIZE, s->nor->size - addr));
        s->nor->status &= ~SPINOR_SR_WEL;
        break;
    case SPINOR_OP_BE:
        if (!(s->nor->status & SPINOR_SR_WEL) || addr >= s->nor->size) {
            break;
        }
        addr &= ~(SPINOR_BLOCK_SIZE - 1);
        memset(s->nor->storage + addr, 0xff,
               MIN(SPINOR_BLOCK_SIZE, s->nor->size - addr));
        s->nor->status &= ~SPINOR_SR_WEL;
        break;
    default:
        qemu_log_mask(LOG_UNIMP, "mt7981-spim: unknown NOR op 0x%02x\n", op);
        break;
    }
}

static void spim_process_nand(Mt7981SpimState *s)
{
    uint32_t cfg3 = s->regs[SPIM_REG_CFG3 / 4];
    uint32_t cfg1 = s->regs[SPIM_REG_CFG1 / 4];
    unsigned cmd_len = (cfg3 >> 8) & 0xf;
    unsigned addr_len = (cfg3 >> 12) & 0xf;
    bool nodata = (cfg3 >> 5) & 1;
    unsigned data_len = 0;
    unsigned rx_len = s->pending_rx_len;
    bool rx = rx_len != 0;

    if (!nodata) {
        unsigned pkt = ((cfg1 >> 16) & 0xffff) + 1;
        unsigned loop = ((cfg1 >> 8) & 0xff) + 1;
        data_len = pkt * loop;
    }
    if (cmd_len == 0) {
        return;
    }
    spinand_exec(s, s->tx_buf[0], s->tx_buf, addr_len,
                 s->tx_buf + cmd_len + addr_len,
                 rx ? 0 : data_len, s->rx_buf, rx_len);
}

static void spim_process_nor(Mt7981SpimState *s)
{
    uint32_t cfg3 = s->regs[SPIM_REG_CFG3 / 4];
    uint32_t cfg1 = s->regs[SPIM_REG_CFG1 / 4];
    unsigned cmd_len = (cfg3 >> 8) & 0xf;
    unsigned addr_len = (cfg3 >> 12) & 0xf;
    bool nodata = (cfg3 >> 5) & 1;
    unsigned data_len = 0;

    if (!nodata) {
        unsigned pkt = ((cfg1 >> 16) & 0xffff) + 1;
        unsigned loop = ((cfg1 >> 8) & 0xff) + 1;
        data_len = pkt * loop;
    }
    if (cmd_len == 0) {
        return;
    }
    spinor_exec(s, s->tx_buf[0], s->tx_buf, cmd_len, addr_len,
                s->tx_buf + cmd_len + addr_len, data_len,
                s->rx_buf, s->pending_rx_len);
}

static void spim_dma_complete(void *opaque)
{
    Mt7981SpimState *s = opaque;

    if (s->tx_dma.active && !mt7981_dma_channel_run(&s->tx_dma)) {
        qemu_log_mask(LOG_GUEST_ERROR, "mt7981-spim: TX DMA failed\n");
        s->status1 = 2;
        qemu_set_irq(s->irq, 1);
        return;
    }
    if (s->is_nor) {
        spim_process_nor(s);
    } else {
        spim_process_nand(s);
    }
    if (s->pending_rx_len) {
        mt7981_dma_channel_start(&s->rx_dma, s->regs[SPIM_REG_RX_DST / 4],
                                 s->pending_rx_len, s->rx_buf, true);
        if (!mt7981_dma_channel_run(&s->rx_dma)) {
            qemu_log_mask(LOG_GUEST_ERROR, "mt7981-spim: RX DMA failed\n");
            s->status1 = 2;
            qemu_set_irq(s->irq, 1);
            return;
        }
    }
    s->status1 = 1;
    qemu_set_irq(s->irq, 1);
}

static void spim_start_transfer(Mt7981SpimState *s)
{
    uint32_t cfg3 = s->regs[SPIM_REG_CFG3 / 4];
    uint32_t cfg1 = s->regs[SPIM_REG_CFG1 / 4];
    uint32_t cmd = s->regs[SPIM_REG_CMD / 4];
    unsigned cmd_len = (cfg3 >> 8) & 0xf;
    unsigned addr_len = (cfg3 >> 12) & 0xf;
    bool nodata = (cfg3 >> 5) & 1;
    unsigned data_len = 0;
    unsigned rx_len = 0;
    unsigned tx_len;
    bool rx;
    bool tx_dma_en = (cmd & SPIM_CMD_TX_DMA) != 0;

    if (!nodata) {
        unsigned pkt = ((cfg1 >> 16) & 0xffff) + 1;
        unsigned loop = ((cfg1 >> 8) & 0xff) + 1;
        data_len = pkt * loop;
    }
    rx = (cmd & SPIM_CMD_RX_DMA) && data_len;
    rx_len = rx ? MIN(data_len, (unsigned)sizeof(s->rx_buf)) : 0;
    tx_len = cmd_len + addr_len + (rx ? 0 : data_len);
    if (tx_len > sizeof(s->tx_buf)) {
        tx_len = sizeof(s->tx_buf);
    }
    if (tx_len && !tx_dma_en) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "mt7981-spim: TX_SRC used without TX_DMA\n");
        s->status1 = 2;
        qemu_set_irq(s->irq, 1);
        return;
    }
    memset(s->tx_buf, 0xff, tx_len);
    memset(s->rx_buf, 0xff, rx_len);
    mt7981_dma_channel_start(&s->tx_dma, s->regs[SPIM_REG_TX_SRC / 4],
                             tx_len, s->tx_buf, false);
    s->pending_rx_len = rx_len;
    s->status1 = 0;
    timer_mod(s->dma_timer, qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) + 1000);
}

static uint64_t spim_read(void *opaque, hwaddr addr, unsigned size)
{
    Mt7981SpimState *s = opaque;

    if (addr == SPIM_REG_STATUS0) {
        qemu_set_irq(s->irq, 0);
    }
    if (addr == SPIM_REG_STATUS1) {
        return s->status1;
    }
    if (addr < sizeof(s->regs)) {
        return s->regs[addr / 4];
    }
    return 0;
}

static void spim_write(void *opaque, hwaddr addr, uint64_t val, unsigned size)
{
    Mt7981SpimState *s = opaque;

    if (addr == SPIM_REG_CMD) {
        qemu_set_irq(s->irq, 0);
        s->regs[addr / 4] = (uint32_t)val & ~SPIM_CMD_ACT;
        if (timer_pending(s->dma_timer)) {
            timer_del(s->dma_timer);
        }
        mt7981_dma_channel_reset(&s->tx_dma);
        mt7981_dma_channel_reset(&s->rx_dma);
        s->pending_rx_len = 0;
        if (val & SPIM_CMD_RST) {
            s->status1 = s->is_nor ? 1 : 0;
            s->regs[addr / 4] &= ~SPIM_CMD_RST;
        } else if (val & SPIM_CMD_ACT) {
            spim_start_transfer(s);
        }
        return;
    }
    if (addr < sizeof(s->regs)) {
        s->regs[addr / 4] = (uint32_t)val;
    }
}

static const MemoryRegionOps spim_ops = {
    .read = spim_read,
    .write = spim_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 4,
};

static void mt7981_spim_realize(DeviceState *dev, Error **errp)
{
    Mt7981SpimState *s = MT7981_SPIM(dev);

    s->status1 = s->is_nor ? 1 : 0;
    s->dma_timer = timer_new_ns(QEMU_CLOCK_VIRTUAL, spim_dma_complete, s);
    memory_region_init_io(&s->mmio, OBJECT(s), &spim_ops, s,
                          s->is_nor ? "mt7981-spim-nor" : "mt7981-spim-nand",
                          0x1000);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->mmio);
    sysbus_init_irq(SYS_BUS_DEVICE(s), &s->irq);
}

static const Property mt7981_spim_props[] = {
    DEFINE_PROP_BOOL("nor", Mt7981SpimState, is_nor, false),
    DEFINE_PROP_BOOL("mt7988", Mt7981SpimState, is_mt7988, false),
};

static void mt7981_spim_class_init(ObjectClass *oc, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(oc);

    dc->realize = mt7981_spim_realize;
    dc->desc = "MediaTek MT7981 SPIM SPI controller";
    device_class_set_props(dc, mt7981_spim_props);
}

static const TypeInfo mt7981_spim_info = {
    .name = TYPE_MT7981_SPIM,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(Mt7981SpimState),
    .class_init = mt7981_spim_class_init,
};

static void mt7981_spim_register_types(void)
{
    type_register_static(&mt7981_spim_info);
}

type_init(mt7981_spim_register_types)
