/*
 * MediaTek MTK MSDC eMMC/SD controller
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "qemu/units.h"
#include "qemu/bswap.h"
#include "qemu/log.h"
#include "hw/core/irq.h"
#include "system/address-spaces.h"
#include "hw/arm/mtk-msdc.h"

#define MSDC_CFG          0x00
#define MSDC_PS           0x08
#define MSDC_TXDATA       0x18
#define MSDC_RXDATA       0x1c
#define MSDC_INT          0x0c
#define MSDC_INTEN        0x10
#define MSDC_FIFOCS       0x14
#define SDC_CMD           0x34
#define SDC_ARG           0x38
#define SDC_RESP0         0x40
#define SDC_RESP1         0x44
#define SDC_RESP2         0x48
#define SDC_RESP3         0x4c
#define SDC_BLK_NUM       0x50
#define MSDC_DMA_SA       0x90
#define MSDC_DMA_CTRL     0x98
#define MSDC_DMA_CFG      0x9c

#define MSDC_CFG_RST      (1u << 2)
#define MSDC_CFG_PIO      (1u << 3)
#define MSDC_CFG_CKSTB    (1u << 7)
#define MSDC_INT_CMDRDY   (1u << 8)
#define MSDC_INT_CMDTMO   (1u << 9)
#define MSDC_INT_XFER_COMPL (1u << 12)
#define MSDC_FIFOCS_CLR   (1u << 31)
#define MSDC_DMA_CTRL_START (1u << 0)
#define MSDC_DMA_CTRL_STOP  (1u << 1)
#define MSDC_DMA_CTRL_RESUME (1u << 2)

#define MSDC_CMD_DATA_EN    (1u << 11)
#define MSDC_CMD_DATA_MULTI (1u << 12)
#define MSDC_CMD_DATA_WRITE (1u << 13)
#define MSDC_CMD_AUTO_CMD23 (1u << 29)

static void msdc_update_irq(MtkMsdcState *s)
{
    uint32_t pending = s->regs[MSDC_INT >> 2] &
                       s->regs[MSDC_INTEN >> 2];
    if (s->irq) {
        qemu_set_irq(s->irq, pending != 0);
    }
}

static void msdc_dma_mem_read(uint64_t addr, void *buf, size_t len)
{
    if (address_space_read(&address_space_memory, addr,
                           MEMTXATTRS_UNSPECIFIED, buf, len) != MEMTX_OK) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "mtk-msdc: DMA read failed at 0x%" PRIx64 "\n", addr);
    }
}

static void msdc_dma_mem_write(uint64_t addr, const void *buf, size_t len)
{
    if (address_space_write(&address_space_memory, addr,
                            MEMTXATTRS_UNSPECIFIED, buf, len) != MEMTX_OK) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "mtk-msdc: DMA write failed at 0x%" PRIx64 "\n", addr);
    }
}

static void msdc_transfer_buf(MtkMsdcState *s, uint64_t addr,
                              uint32_t len)
{
    uint8_t buf[4096];
    uint32_t done = 0;

    while (done < len) {
        uint32_t n = MIN(len - done, (uint32_t)sizeof(buf));
        if (s->data_write) {
            msdc_dma_mem_read(addr + done, buf, n);
            sdbus_write_data(&s->sdbus, buf, n);
        } else {
            sdbus_read_data(&s->sdbus, buf, n);
            msdc_dma_mem_write(addr + done, buf, n);
        }
        done += n;
    }
}

static void msdc_dma_run(MtkMsdcState *s)
{
    uint32_t gpd[8];
    uint32_t gpd_info, gpd_ptr;
    uint64_t rem = (uint64_t)s->data_blksz * s->data_blocks;

    if (!s->data_pending) {
        return;
    }
    msdc_dma_mem_read(s->regs[MSDC_DMA_SA >> 2], gpd, sizeof(gpd));
    gpd_info = ldl_le_p(&gpd[0]);
    gpd_ptr = ldl_le_p(&gpd[2]);

    if (gpd_info & 2u) {
        uint64_t bd_addr = gpd_ptr;
        while (rem > 0) {
            uint32_t bd[4];
            uint32_t bd_info, bd_ptr, bd_len;

            msdc_dma_mem_read(bd_addr, bd, sizeof(bd));
            bd_info = ldl_le_p(&bd[0]);
            bd_ptr = ldl_le_p(&bd[2]);
            bd_len = ldl_le_p(&bd[3]) & 0xffffffu;
            if (bd_len > rem) {
                bd_len = rem;
            }
            if (bd_len) {
                msdc_transfer_buf(s, ((uint64_t)(bd_info >> 28) << 32) | bd_ptr,
                                  bd_len);
                rem -= bd_len;
            }
            if (bd_info & 1u) {
                break;
            }
            bd_addr = ldl_le_p(&bd[1]);
        }
    } else {
        uint32_t gpd_len = ldl_le_p(&gpd[3]) & 0xffffu;
        if (gpd_len > rem) {
            gpd_len = rem;
        }
        if (gpd_len) {
            msdc_transfer_buf(s, ((uint64_t)(gpd_info >> 28) << 32) | gpd_ptr,
                              gpd_len);
            rem -= gpd_len;
        }
    }

    s->data_pending = false;
    s->regs[MSDC_INT >> 2] |= MSDC_INT_XFER_COMPL;
    msdc_update_irq(s);
}

static void msdc_pio_fill_read(MtkMsdcState *s)
{
    uint32_t n;

    if (s->pio_pos < s->pio_len || !s->pio_rem) {
        return;
    }
    n = MIN(s->pio_rem, (uint32_t)sizeof(s->pio_buf));
    sdbus_read_data(&s->sdbus, s->pio_buf, n);
    s->pio_pos = 0;
    s->pio_len = n;
    s->pio_rem -= n;
}

static uint8_t msdc_pio_read_byte(MtkMsdcState *s)
{
    uint8_t v;

    if (s->pio_pos >= s->pio_len) {
        msdc_pio_fill_read(s);
    }
    if (s->pio_pos >= s->pio_len) {
        return 0;
    }
    v = s->pio_buf[s->pio_pos++];
    if (s->pio_pos >= s->pio_len && !s->pio_rem) {
        s->pio_pos = s->pio_len = 0;
        s->data_pending = false;
        s->regs[MSDC_INT >> 2] |= MSDC_INT_XFER_COMPL;
        msdc_update_irq(s);
    }
    return v;
}

static void msdc_do_command(MtkMsdcState *s, uint32_t rawcmd)
{
    SDRequest req;
    uint8_t resp[16];
    size_t rlen;

    s->data_pending = false;
    req.cmd = rawcmd & 0x3f;
    req.arg = s->regs[SDC_ARG >> 2];
    req.crc = 0;
    memset(resp, 0, sizeof(resp));
    if (rawcmd & MSDC_CMD_AUTO_CMD23) {
        SDRequest req23 = {
            .cmd = 23,
            .arg = s->regs[SDC_BLK_NUM >> 2] & 0xffff,
            .crc = 0,
        };
        sdbus_do_command(&s->sdbus, &req23, resp, sizeof(resp));
    }
    memset(resp, 0, sizeof(resp));
    rlen = sdbus_do_command(&s->sdbus, &req, resp, sizeof(resp));

    if (rlen == 4) {
        s->regs[SDC_RESP0 >> 2] = ldl_be_p(&resp[0]);
        s->regs[SDC_RESP1 >> 2] = 0;
        s->regs[SDC_RESP2 >> 2] = 0;
        s->regs[SDC_RESP3 >> 2] = 0;
    } else if (rlen == 16) {
        s->regs[SDC_RESP0 >> 2] = ldl_be_p(&resp[12]);
        s->regs[SDC_RESP1 >> 2] = ldl_be_p(&resp[8]);
        s->regs[SDC_RESP2 >> 2] = ldl_be_p(&resp[4]);
        s->regs[SDC_RESP3 >> 2] = ldl_be_p(&resp[0]);
    }

    if (((rawcmd >> 7) & 7) && rlen == 0) {
        s->regs[MSDC_INT >> 2] |= MSDC_INT_CMDTMO;
        msdc_update_irq(s);
        return;
    }

    if (rawcmd & (MSDC_CMD_DATA_EN | MSDC_CMD_DATA_MULTI)) {
        bool pio = !!(s->regs[MSDC_CFG >> 2] & MSDC_CFG_PIO);

        s->data_pending = true;
        s->data_write = !!(rawcmd & MSDC_CMD_DATA_WRITE);
        s->data_blksz = (rawcmd >> 16) & 0xfff;
        s->data_blocks = s->regs[SDC_BLK_NUM >> 2];
        if (!s->data_blocks) {
            s->data_blocks = 1;
        }
        if (pio) {
            uint32_t total = s->data_blksz * s->data_blocks;
            s->pio_total = total;
            s->pio_pos = s->pio_len = 0;
            s->pio_sent = 0;
            if (s->data_write) {
                s->pio_rem = 0;
            } else {
                s->pio_rem = total;
                msdc_pio_fill_read(s);
            }
        }
    }

    s->regs[MSDC_INT >> 2] |= MSDC_INT_CMDRDY;
    msdc_update_irq(s);
}

static uint64_t msdc_read(void *opaque, hwaddr addr, unsigned size)
{
    MtkMsdcState *s = opaque;
    uint32_t off = addr & 0xfff;
    uint32_t v = s->regs[off >> 2];

    switch (off) {
    case MSDC_CFG:
        v |= MSDC_CFG_CKSTB;
        break;
    case MSDC_PS:
        v |= 0xffu << 16;
        v |= 1u << 24;
        if (sdbus_get_inserted(&s->sdbus)) {
            v &= ~(1u << 1);
        } else {
            v |= 1u << 1;
        }
        break;
    case MSDC_FIFOCS:
        msdc_pio_fill_read(s);
        v = (s->pio_len - s->pio_pos) & 0xff;
        break;
    case MSDC_RXDATA:
        if (size == 1) {
            v = msdc_pio_read_byte(s);
        } else {
            v = (uint32_t)msdc_pio_read_byte(s) |
                ((uint32_t)msdc_pio_read_byte(s) << 8) |
                ((uint32_t)msdc_pio_read_byte(s) << 16) |
                ((uint32_t)msdc_pio_read_byte(s) << 24);
        }
        break;
    case MSDC_DMA_CFG:
        v &= ~1u;
        break;
    default:
        break;
    }
    return v;
}

static void msdc_write(void *opaque, hwaddr addr, uint64_t val, unsigned size)
{
    MtkMsdcState *s = opaque;
    uint32_t off = addr & 0xfff;
    uint32_t v = (uint32_t)val;

    switch (off) {
    case MSDC_CFG:
        if (v & MSDC_CFG_RST) {
            s->data_pending = false;
            s->pio_pos = s->pio_len = 0;
            s->pio_rem = s->pio_total = s->pio_sent = 0;
        }
        v &= ~MSDC_CFG_RST;
        s->regs[off >> 2] = v;
        break;
    case MSDC_INT:
        s->regs[MSDC_INT >> 2] &= ~v;
        msdc_update_irq(s);
        break;
    case MSDC_FIFOCS:
        if (v & MSDC_FIFOCS_CLR) {
            s->pio_pos = s->pio_len = 0;
            s->pio_rem = 0;
        }
        s->regs[off >> 2] = 0;
        break;
    case MSDC_TXDATA: {
        uint8_t b[4];
        uint32_t n = size;
        uint32_t i;

        if (n > sizeof(b)) {
            n = sizeof(b);
        }
        for (i = 0; i < n; i++) {
            b[i] = (uint8_t)(v >> (i * 8));
        }
        if (s->data_pending && s->data_write) {
            sdbus_write_data(&s->sdbus, b, n);
            s->pio_sent += n;
            if (s->pio_sent >= s->pio_total) {
                s->data_pending = false;
                s->regs[MSDC_INT >> 2] |= MSDC_INT_XFER_COMPL;
                msdc_update_irq(s);
            }
        }
        break;
    }
    case SDC_CMD:
        s->regs[off >> 2] = v;
        msdc_do_command(s, v);
        break;
    case MSDC_DMA_CTRL:
        s->regs[off >> 2] = v & ~(MSDC_DMA_CTRL_START |
                                       MSDC_DMA_CTRL_STOP |
                                       MSDC_DMA_CTRL_RESUME);
        if (v & MSDC_DMA_CTRL_START) {
            msdc_dma_run(s);
        }
        break;
    default:
        s->regs[off >> 2] = v;
        break;
    }
}

static const MemoryRegionOps msdc_ops = {
    .read = msdc_read,
    .write = msdc_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 4,
};


static void mtk_msdc_realize(DeviceState *dev, Error **errp)
{
    MtkMsdcState *s = MTK_MSDC(dev);

    qbus_init(&s->sdbus, sizeof(s->sdbus), TYPE_MTK_MSDC_BUS,
              DEVICE(s), "sd-bus");
    memory_region_init_io(&s->mmio, OBJECT(s), &msdc_ops, s,
                          "mtk-msdc", 0x1000);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->mmio);
    sysbus_init_irq(SYS_BUS_DEVICE(s), &s->irq);
}

static void mtk_msdc_class_init(ObjectClass *oc, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(oc);

    dc->realize = mtk_msdc_realize;
    dc->desc = "MediaTek MTK MSDC eMMC/SD controller";
}

static const TypeInfo mtk_msdc_types[] = {
    {
        .name = TYPE_MTK_MSDC,
        .parent = TYPE_SYS_BUS_DEVICE,
        .instance_size = sizeof(MtkMsdcState),
        .class_init = mtk_msdc_class_init,
    },
    {
        .name = TYPE_MTK_MSDC_BUS,
        .parent = TYPE_SD_BUS,
        .instance_size = sizeof(SDBus),
    },
};

DEFINE_TYPES(mtk_msdc_types)
