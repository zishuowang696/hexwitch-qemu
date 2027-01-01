/*
 * MT7981 SPI-NAND and SPI-NOR flash chip models
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include <zlib.h>
#include "qapi/error.h"
#include "qemu/log.h"
#include "qemu/error-report.h"
#include "hw/core/qdev-properties.h"
#include "hw/core/qdev-properties-system.h"
#include "system/block-backend-io.h"
#include "system/block-backend-global-state.h"
#include "hw/arm/mt7981-flash.h"

static bool mt7981_nand_page_crc_valid(const uint8_t *page)
{
    const uint8_t *oob = page + MT7981_NAND_PAGE;
    uint32_t stored = (uint32_t)oob[8] | ((uint32_t)oob[9] << 8) |
                      ((uint32_t)oob[10] << 16) | ((uint32_t)oob[11] << 24);
    return stored == (uint32_t)crc32(0, page, MT7981_NAND_PAGE);
}

static bool mt7981_nand_is_packed(const uint8_t *buf, size_t len)
{
    size_t pages;

    if (len < MT7981_NAND_STRIDE || len % MT7981_NAND_STRIDE != 0) {
        return false;
    }
    pages = len / MT7981_NAND_STRIDE;
    for (size_t i = 0; i < MIN(pages, (size_t)3); i++) {
        if (!mt7981_nand_page_crc_valid(buf + i * MT7981_NAND_STRIDE)) {
            return false;
        }
    }
    return true;
}

static void mt7981_nand_page_set_crc(uint8_t *page)
{
    uint8_t *oob = page + MT7981_NAND_PAGE;
    uint32_t crc = (uint32_t)crc32(0, page, MT7981_NAND_PAGE);

    oob[8] = crc & 0xff;
    oob[9] = (crc >> 8) & 0xff;
    oob[10] = (crc >> 16) & 0xff;
    oob[11] = (crc >> 24) & 0xff;
}

/*
 * Grow the backing file to `max_file` with erased (0xff) bytes.  Guest UBI
 * sees 1024 blocks and may write PEBs beyond the factory image; writes past
 * the file end used to be dropped, leaving UBI half-written ("No volume named
 * fip", or /overlay changes lost across reboot).
 */
static bool mt7981_nand_grow_backing(Mt7981Nand *s, uint64_t from, uint64_t max_file)
{
    Error *err = NULL;
    uint8_t *fill;
    uint64_t cur;

    if (from >= max_file) {
        s->backing_size = max_file;
        return true;
    }
    if (blk_truncate(s->blk, (int64_t)max_file, true,
                     PREALLOC_MODE_OFF, 0, &err) < 0) {
        error_report("mt7981-nand: failed to grow backing image: %s",
                     err ? error_get_pretty(err) : "unknown");
        error_free(err);
        return false;
    }
    fill = g_malloc(65536);
    memset(fill, 0xff, 65536);
    for (cur = from; cur < max_file; cur += 65536) {
        uint64_t chunk = MIN((uint64_t)65536, max_file - cur);
        if (blk_pwrite(s->blk, cur, chunk, fill, 0) < 0) {
            break;
        }
    }
    g_free(fill);
    s->backing_size = max_file;
    return true;
}

/*
 * The simulator's NAND controller (BootROM SNF / Linux NFI) expects raw
 * 2KiB+64B pages with a CRC32 in OOB[8..11].  Official OpenWrt
 * openwrt-*-openwrt_one-snand-factory.bin images contain only the 2KiB data
 * stream (the flasher normally lets the NAND chip generate ECC/OOB).  Accept
 * such data-only images directly and expand them into the 2KiB+64B layout in
 * memory, while still accepting already packed nand-full.bin images.
 */
static bool mt7981_nand_load_image(Mt7981Nand *s, int64_t len)
{
    int64_t n = MIN((int64_t)s->size, len);
    uint8_t *raw;
    size_t pages, max_pages;

    s->backing_data_only = false;
    if (len >= MT7981_NAND_PAGE && len % MT7981_NAND_PAGE == 0) {
        raw = g_malloc((size_t)len);
        if (blk_pread(s->blk, 0, len, raw, 0) < 0) {
            g_free(raw);
            return false;
        }
        if (mt7981_nand_is_packed(raw, (size_t)len)) {
            memcpy(s->storage, raw, (size_t)n);
            /*
             * Packed images map 1:1 to the 2112-byte stride; grow to the full
             * model size with erased pages so UBI writes at high PEBs persist.
             */
            if ((uint64_t)len < (uint64_t)s->size) {
                mt7981_nand_grow_backing(s, (uint64_t)len, s->size);
            }
        } else {
            pages = (size_t)len / MT7981_NAND_PAGE;
            max_pages = s->size / MT7981_NAND_STRIDE;
            for (size_t i = 0; i < pages && i < max_pages; i++) {
                uint8_t *dst = s->storage + i * MT7981_NAND_STRIDE;
                const uint8_t *src = raw + i * MT7981_NAND_PAGE;

                memcpy(dst, src, MT7981_NAND_PAGE);
                memset(dst + MT7981_NAND_PAGE, 0xff, MT7981_NAND_OOB);
                mt7981_nand_page_set_crc(dst);
            }
            s->backing_data_only = true;
            if ((uint64_t)len < (uint64_t)max_pages * MT7981_NAND_PAGE) {
                mt7981_nand_grow_backing(s, (uint64_t)len,
                                         (uint64_t)max_pages * MT7981_NAND_PAGE);
            }
        }
        g_free(raw);
        return true;
    }

    if (blk_pread(s->blk, 0, n, s->storage, 0) < 0) {
        return false;
    }
    return true;
}

static void mt7981_nand_realize(DeviceState *dev, Error **errp)
{
    Mt7981Nand *s = MT7981_NAND(dev);

    s->size = MT7981_NAND_SIZE;
    s->storage = g_malloc(s->size);
    memset(s->storage, 0xff, s->size);
    s->backing_size = 0;
    s->backing_data_only = false;

    if (s->blk) {
        uint64_t perm = BLK_PERM_CONSISTENT_READ |
                        (blk_supports_write_perm(s->blk)
                             ? (BLK_PERM_WRITE | BLK_PERM_RESIZE) : 0);
        int64_t len;

        if (blk_set_perm(s->blk, perm, BLK_PERM_ALL, errp) < 0) {
            g_free(s->storage);
            s->storage = NULL;
            return;
        }
        len = blk_getlength(s->blk);
        if (len > 0) {
            s->backing_size = MIN((uint64_t)s->size, (uint64_t)len);
            if (!mt7981_nand_load_image(s, len)) {
                error_setg(errp, "mt7981-nand: failed to read NAND image");
                g_free(s->storage);
                s->storage = NULL;
            }
        }
    }
}

static int mt7981_nand_persist(Mt7981Nand *s, uint64_t off,
                               const uint8_t *buf, size_t len)
{
    uint64_t end = off + len;

    if (!s->blk || !s->backing_size || off >= s->size) {
        return 0;
    }
    end = MIN(end, (uint64_t)s->size);
    if (!s->backing_data_only) {
        uint64_t file_end = MIN(end, s->backing_size);
        if (file_end <= off) {
            return 0;
        }
        if (blk_pwrite(s->blk, off, file_end - off, buf, 0) < 0) {
            qemu_log_mask(LOG_GUEST_ERROR,
                          "mt7981-nand: failed to persist write to backing image\n");
            return -1;
        }
        return 0;
    }

    for (uint64_t pos = off; pos < end;) {
        uint64_t page = pos / MT7981_NAND_STRIDE;
        uint64_t page_off = pos % MT7981_NAND_STRIDE;
        uint64_t chunk = MIN(end - pos, (uint64_t)MT7981_NAND_STRIDE - page_off);
        uint64_t data_len = 0;

        if (page_off < MT7981_NAND_PAGE) {
            uint64_t file_off = page * MT7981_NAND_PAGE + page_off;
            data_len = MIN(chunk, (uint64_t)MT7981_NAND_PAGE - page_off);
            if (file_off >= s->backing_size) {
                /* Beyond the prepared file: cannot persist (should not happen). */
                pos += chunk;
                continue;
            }
            data_len = MIN(data_len, s->backing_size - file_off);
            if (data_len && blk_pwrite(s->blk, file_off, data_len,
                                       s->storage + pos, 0) < 0) {
                qemu_log_mask(LOG_GUEST_ERROR,
                              "mt7981-nand: failed to persist write to backing image\n");
                return -1;
            }
        }
        pos += chunk;
    }
    return 0;
}

int mt7981_nand_write(Mt7981Nand *s, uint64_t off, const void *buf, size_t len)
{
    if (!s || !s->storage || off > s->size || len > s->size - off) {
        return -1;
    }
    memcpy(s->storage + off, buf, len);
    /* Keep the simulator's OOB CRC in sync for full-page NFI/SNF writes. */
    if (len == MT7981_NAND_STRIDE && off % MT7981_NAND_STRIDE == 0) {
        mt7981_nand_page_set_crc(s->storage + off);
    }
    return mt7981_nand_persist(s, off, s->storage + off, len);
}

int mt7981_nand_erase(Mt7981Nand *s, uint64_t off, size_t len)
{
    if (!s || !s->storage || off > s->size || len > s->size - off) {
        return -1;
    }
    memset(s->storage + off, 0xff, len);
    return mt7981_nand_persist(s, off, s->storage + off, len);
}

static void mt7981_nand_unrealize(DeviceState *dev)
{
    Mt7981Nand *s = MT7981_NAND(dev);

    g_free(s->storage);
    s->storage = NULL;
}

static const Property mt7981_nand_props[] = {
    DEFINE_PROP_DRIVE("drive", Mt7981Nand, blk),
};

static void mt7981_nand_class_init(ObjectClass *oc, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(oc);

    dc->realize = mt7981_nand_realize;
    dc->unrealize = mt7981_nand_unrealize;
    dc->desc = "MediaTek MT7981 SPI-NAND flash";
    device_class_set_props(dc, mt7981_nand_props);
}

static const TypeInfo mt7981_nand_info = {
    .name = TYPE_MT7981_NAND,
    .parent = TYPE_DEVICE,
    .instance_size = sizeof(Mt7981Nand),
    .class_init = mt7981_nand_class_init,
};

static void mt7981_nand_register_types(void)
{
    type_register_static(&mt7981_nand_info);
}

type_init(mt7981_nand_register_types)

Mt7981Nor *mt7981_nor_new(void)
{
    Mt7981Nor *nor = g_new0(Mt7981Nor, 1);
    static const uint8_t mac0[6] = { 0x02, 0x11, 0x22, 0x33, 0x44, 0x55 };
    static const uint8_t mac1[6] = { 0x02, 0x11, 0x22, 0x33, 0x44, 0x56 };
    uint8_t *eep;

    nor->size = MT7981_NOR_SIZE;
    nor->storage = g_malloc(nor->size);
    memset(nor->storage, 0xff, nor->size);

    eep = nor->storage + 0x40000;
    memset(eep, 0, 0x1000);
    eep[0] = 0x81;
    eep[1] = 0x79;
    memcpy(eep + 4, mac1, sizeof(mac1));
    memcpy(nor->storage + 0x40024, mac0, sizeof(mac0));
    eep[0x190] = 0x02; /* band0: 2GHz, 2 paths */
    eep[0x191] = 0x42; /* band1: 5GHz, 2 paths */
    eep[0x192] = 0x40; /* stream num 2 */
    eep[0x193] = 0x40;
    for (int i = 0; i < 32; i++) {
        eep[0x441 + i] = 0x20; /* basic TX power */
    }
    return nor;
}

void mt7981_nor_free(Mt7981Nor *nor)
{
    if (!nor) {
        return;
    }
    g_free(nor->storage);
    g_free(nor);
}
