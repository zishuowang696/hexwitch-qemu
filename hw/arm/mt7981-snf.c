/*
 * MediaTek MT7981 SNFI/SNF serial NAND MAC
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "qemu/units.h"
#include "qemu/bswap.h"
#include "qemu/log.h"
#include "hw/arm/mt7981-snf.h"

#define SNF_MAC_CTL           0x000 /* global 0x500 */
#define SF_MAC_EN             BIT(3)
#define SF_TRIG               BIT(2)
#define WIP_READY             BIT(1)
#define WIP                   BIT(0)

#define SNF_MAC_OUTL          0x004
#define SNF_MAC_INL           0x008
#define SNF_RD_CTL2           0x010
#define SNF_RD_CTL3           0x014
#define SNF_PG_CTL1           0x024
#define SNF_PG_CTL2           0x028
#define SNF_MISC_CTL          0x038
#define SNF_MISC_CTL2         0x03c
#define SNF_DLY_CTL3          0x048
#define SNF_STA_CTL1          0x050
#define SNF_CFG               0x05c
#define SNF_GPRAM             0x300
#define SNF_GPRAM_SIZE        0xa0

#define SW_RST                BIT(28)
#define CUS_PG_DONE           BIT(28)
#define CUS_READ_DONE         BIT(27)
#define SNF_ECC_ERR           BIT(29)

#define SNAND_CMD_READ_ID         0x9f
#define SNAND_CMD_READ_FROM_CACHE 0x03
#define SNAND_CMD_READ_TO_CACHE   0x13
#define SNAND_CMD_WRITE_ENABLE    0x06
#define SNAND_CMD_PROGRAM_EXECUTE 0x10
#define SNAND_CMD_BLOCK_ERASE     0xd8
#define SNAND_CMD_RESET           0xff
#define SNAND_CMD_GET_FEATURE     0x0f
#define SNAND_CMD_SET_FEATURE     0x1f

#define SNAND_STATUS_WEL      BIT(1)
#define SNAND_STATUS_OIP      BIT(0)

static uint32_t snf_reg32(Mt7981SnfState *s, hwaddr off)
{
    if (off + 4 > sizeof(s->regs)) {
        return 0;
    }
    return ldl_le_p(&s->regs[off]);
}

static void snf_set_reg32(Mt7981SnfState *s, hwaddr off, uint32_t val)
{
    if (off + 4 <= sizeof(s->regs)) {
        stl_le_p(&s->regs[off], val);
    }
}

void mt7981_snf_set_nand(Mt7981SnfState *s, Mt7981Nand *nand)
{
    s->nand = nand;
}

void mt7981_snf_set_program_data(Mt7981SnfState *s, const uint8_t *data)
{
    s->program_data = data;
}

bool mt7981_snf_read_current_page(Mt7981SnfState *s, uint8_t *buf)
{
    uint64_t off;
    uint32_t i;

    if (!s->nand || !s->current_page_valid) {
        memset(buf, 0xff, MT7981_NAND_STRIDE);
        return false;
    }
    off = (uint64_t)s->current_page * MT7981_NAND_STRIDE;
    if (off >= s->nand->size) {
        memset(buf, 0xff, MT7981_NAND_STRIDE);
        return false;
    }
    for (i = 0; i < MT7981_NAND_STRIDE; i++) {
        buf[i] = (off + i < s->nand->size) ? s->nand->storage[off + i] : 0xff;
    }
    return true;
}

void mt7981_snf_clear_dma_status(Mt7981SnfState *s)
{
    uint32_t sta = snf_reg32(s, SNF_STA_CTL1);

    sta &= ~(CUS_PG_DONE | CUS_READ_DONE | SNF_ECC_ERR);
    snf_set_reg32(s, SNF_STA_CTL1, sta);
}

void mt7981_snf_set_dma_status(Mt7981SnfState *s, bool to_guest, bool error)
{
    uint32_t sta = snf_reg32(s, SNF_STA_CTL1);

    sta |= to_guest ? CUS_READ_DONE : CUS_PG_DONE;
    if (error) {
        sta |= SNF_ECC_ERR;
    }
    snf_set_reg32(s, SNF_STA_CTL1, sta);
}

static void snf_mac_exec(Mt7981SnfState *s)
{
    uint8_t *gp = &s->regs[SNF_GPRAM];
    uint32_t outlen = snf_reg32(s, SNF_MAC_OUTL);
    uint32_t inlen = snf_reg32(s, SNF_MAC_INL);
    uint8_t op;

    if (outlen > SNF_GPRAM_SIZE || inlen > SNF_GPRAM_SIZE ||
        outlen + inlen > SNF_GPRAM_SIZE) {
        return;
    }
    if (outlen == 0) {
        return;
    }
    op = gp[0];
    switch (op) {
    case SNAND_CMD_READ_TO_CACHE: {
        uint32_t page = ((uint32_t)gp[1] << 16) |
                        ((uint32_t)gp[2] << 8) | gp[3];
        s->current_page = page;
        s->current_page_valid = true;
        break;
    }
    case SNAND_CMD_PROGRAM_EXECUTE: {
        uint32_t page = ((uint32_t)gp[1] << 16) |
                        ((uint32_t)gp[2] << 8) | gp[3];
        uint64_t off = (uint64_t)page * MT7981_NAND_STRIDE;

        if (s->program_data &&
            off + MT7981_NAND_STRIDE <= s->nand->size) {
            mt7981_nand_write(s->nand, off, s->program_data,
                              MT7981_NAND_STRIDE);
        }
        s->nand_status &= ~SNAND_STATUS_WEL;
        s->program_data = NULL;
        break;
    }
    case SNAND_CMD_BLOCK_ERASE: {
        uint32_t page = ((uint32_t)gp[1] << 16) |
                        ((uint32_t)gp[2] << 8) | gp[3];
        uint32_t block = page / MT7981_NAND_PAGES_PER_BLOCK;
        uint64_t off = (uint64_t)block * MT7981_NAND_PAGES_PER_BLOCK *
                       MT7981_NAND_STRIDE;
        uint64_t len = (uint64_t)MT7981_NAND_PAGES_PER_BLOCK *
                       MT7981_NAND_STRIDE;

        if (off + len <= s->nand->size) {
            mt7981_nand_erase(s->nand, off, len);
        }
        s->nand_status &= ~SNAND_STATUS_WEL;
        break;
    }
    case SNAND_CMD_WRITE_ENABLE:
        s->nand_status |= SNAND_STATUS_WEL;
        break;
    case SNAND_CMD_RESET:
        s->nand_status = 0;
        s->current_page_valid = false;
        s->spi_cfg = 0;
        s->program_data = NULL;
        break;
    case SNAND_CMD_GET_FEATURE: {
        uint8_t reg = outlen > 1 ? gp[1] : 0;
        uint8_t val = 0;

        if (reg == 0xb0) {
            val = s->spi_cfg;
        } else if (reg == 0xc0) {
            val = s->nand_status & ~SNAND_STATUS_OIP;
        }
        for (uint32_t i = 0; i < inlen; i++) {
            gp[outlen + i] = val;
        }
        break;
    }
    case SNAND_CMD_SET_FEATURE:
        if (outlen > 2 && gp[1] == 0xb0) {
            s->spi_cfg = gp[2];
        }
        break;
    case SNAND_CMD_READ_ID: {
        static const uint8_t id[4] = { 0x00, 0xef, 0xaa, 0x21 };
        for (uint32_t i = 0; i < inlen; i++) {
            gp[outlen + i] = i < sizeof(id) ? id[i] : 0xff;
        }
        break;
    }
    default:
        break;
    }
}

static uint64_t mt7981_snf_read(void *opaque, hwaddr addr, unsigned size)
{
    Mt7981SnfState *s = opaque;
    uint64_t ret = 0;

    for (unsigned i = 0; i < size; i++) {
        if (addr + i < sizeof(s->regs)) {
            ret |= ((uint64_t)s->regs[addr + i]) << (8 * i);
        }
    }
    return ret;
}

static void mt7981_snf_write(void *opaque, hwaddr addr, uint64_t val,
                             unsigned size)
{
    Mt7981SnfState *s = opaque;

    if (addr + size > sizeof(s->regs)) {
        return;
    }
    for (unsigned i = 0; i < size; i++) {
        s->regs[addr + i] = (uint8_t)(val >> (8 * i));
    }

    if (addr == SNF_MAC_CTL) {
        uint32_t v = snf_reg32(s, SNF_MAC_CTL);
        if (v & SF_TRIG) {
            snf_mac_exec(s);
            snf_set_reg32(s, SNF_MAC_CTL, (v & SF_MAC_EN) | WIP_READY);
        }
    } else if (addr == SNF_MISC_CTL) {
        uint32_t v = snf_reg32(s, SNF_MISC_CTL);
        if (v & SW_RST) {
            snf_set_reg32(s, SNF_STA_CTL1, 0);
            snf_set_reg32(s, SNF_MAC_CTL, 0);
            v &= ~SW_RST;
            snf_set_reg32(s, SNF_MISC_CTL, v);
        }
    } else if (addr == SNF_STA_CTL1) {
        uint32_t sta = snf_reg32(s, SNF_STA_CTL1);
        snf_set_reg32(s, SNF_STA_CTL1, sta & ~(uint32_t)val);
    }
}

static const MemoryRegionOps mt7981_snf_ops = {
    .read = mt7981_snf_read,
    .write = mt7981_snf_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 4,
};

static void mt7981_snf_realize(DeviceState *dev, Error **errp)
{
    Mt7981SnfState *s = MT7981_SNF(dev);

    memory_region_init_io(&s->mmio, OBJECT(s), &mt7981_snf_ops, s,
                          "mt7981-snf", MT7981_SNF_REG_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->mmio);
}

static void mt7981_snf_class_init(ObjectClass *oc, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(oc);

    dc->realize = mt7981_snf_realize;
    dc->desc = "MediaTek MT7981 SNFI/SNF serial NAND MAC";
}

static const TypeInfo mt7981_snf_info = {
    .name = TYPE_MT7981_SNF,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(Mt7981SnfState),
    .class_init = mt7981_snf_class_init,
};

static void mt7981_snf_register_types(void)
{
    type_register_static(&mt7981_snf_info);
}

type_init(mt7981_snf_register_types)
