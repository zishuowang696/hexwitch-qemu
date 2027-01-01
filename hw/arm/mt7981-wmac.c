/*
 * MediaTek MT7981 WMAC / mt7915 MCU model
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "qemu/units.h"
#include "qemu/bswap.h"
#include "qemu/log.h"
#include "hw/core/irq.h"
#include "system/address-spaces.h"
#include "hw/arm/mt7981-wmac.h"

#define WMAC_MCUQ_WM_RING   0x24410ULL
#define WMAC_MCUQ_WA_RING   0x24440ULL
#define WMAC_MCUQ_FWDL_RING 0x24400ULL
#define WMAC_RXQ_MCU_RING   0x24500ULL

static uint32_t wmac_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static void wmac_put_le32(uint8_t *p, uint32_t v)
{
    p[0] = v;
    p[1] = v >> 8;
    p[2] = v >> 16;
    p[3] = v >> 24;
}

static uint32_t wmac_reg_get(Mt7981WmacState *s, hwaddr abs_addr)
{
    gpointer v = g_hash_table_lookup(
        s->regs, (gpointer)(uintptr_t)abs_addr);
    return (uint32_t)(uintptr_t)v;
}

static void wmac_reg_set(Mt7981WmacState *s, hwaddr abs_addr,
                         uint32_t val)
{
    g_hash_table_insert(s->regs,
                        (gpointer)(uintptr_t)abs_addr,
                        (gpointer)(uintptr_t)val);
}

static void wmac_update_irq(Mt7981WmacState *s)
{
    qemu_set_irq(s->irq,
                 (s->int_pending & s->int_mask) ? 1 : 0);
}

static void wmac_mcu_send_response(Mt7981WmacState *s, uint8_t seq,
                                   uint8_t result)
{
    uint32_t desc_base = wmac_reg_get(s, WMAC_RXQ_MCU_RING);
    uint32_t ndesc = wmac_reg_get(s, WMAC_RXQ_MCU_RING + 4);
    uint8_t desc[16];
    uint32_t buf0, ctrl;
    uint8_t ev[40];
    int guard = 0;

    if (!desc_base || !ndesc || ndesc > 4096)
        return;

    for (;;) {
        uint32_t idx = s->rx_tail;
        address_space_read(&address_space_memory, desc_base + idx * 16,
                           MEMTXATTRS_UNSPECIFIED, desc, sizeof(desc));
        buf0 = wmac_le32(desc);
        if (buf0)
            break;
        s->rx_tail = (idx + 1) % ndesc;
        if (++guard >= (int)ndesc)
            return;
    }

    memset(ev, 0, sizeof(ev));
    wmac_put_le32(ev, (7u << 27) | sizeof(ev)); /* PKT_TYPE_RX_EVENT */
    ev[24] = sizeof(ev) & 0xff;
    ev[25] = sizeof(ev) >> 8;
    ev[28] = 0;          /* eid */
    ev[29] = seq;
    ev[30] = 0;          /* option */
    ev[31] = 0;
    ev[32] = result;     /* ext_eid / PATCH_SEM result byte */
    ev[33] = 0;
    ev[34] = 0;
    ev[35] = 0;

    address_space_write(&address_space_memory, buf0, MEMTXATTRS_UNSPECIFIED,
                        ev, sizeof(ev));
    ctrl = ((uint32_t)sizeof(ev) << 16) | (1u << 30) | (1u << 31);
    wmac_put_le32(desc + 4, ctrl);
    address_space_write(&address_space_memory,
                        desc_base + s->rx_tail * 16 + 4,
                        MEMTXATTRS_UNSPECIFIED, desc + 4, 4);

    s->rx_tail = (s->rx_tail + 1) % ndesc;
    s->int_pending |= 1u; /* MT_INT_RX(MT_RXQ_MCU) = BIT(0) */
    wmac_update_irq(s);
}

static void wmac_process_tx_desc(Mt7981WmacState *s,
                                 uint32_t desc_base, uint32_t idx,
                                 uint32_t ndesc)
{
    uint8_t desc[16], data[4096];
    uint32_t buf0, ctrl, len;
    uint8_t seq, result = 0;
    bool normal;

    address_space_read(&address_space_memory, desc_base + idx * 16,
                       MEMTXATTRS_UNSPECIFIED, desc, sizeof(desc));
    buf0 = wmac_le32(desc);
    ctrl = wmac_le32(desc + 4);
    len = (ctrl >> 16) & 0x3fff;
    if (!buf0 || len < 40 || len > sizeof(data))
        return;
    address_space_read(&address_space_memory, buf0, MEMTXATTRS_UNSPECIFIED,
                       data, len);
    if (data[37] != 0xa0)
        return;

    seq = data[39];
    normal = ((data[34] | (data[35] << 8)) == 0x8000);
    if (normal && data[36] == 0x10) {
        /* PATCH_SEM_CONTROL: payload op 0=release, 1=get */
        uint8_t op = len > 64 ? data[64] : 0;
        result = op ? 2 : 3;
    } else if (normal && data[36] == 0x02) {
        /* FW_START_REQ */
        s->fw_state = 7; /* FW_STATE_RDY */
    }
    wmac_mcu_send_response(s, seq, result);
}

static void wmac_tx_kick(Mt7981WmacState *s, int ring_idx,
                         hwaddr ring_addr)
{
    uint32_t desc_base = wmac_reg_get(s, ring_addr + 0);
    uint32_t ndesc = wmac_reg_get(s, ring_addr + 4);
    uint32_t head = wmac_reg_get(s, ring_addr + 8);
    uint32_t tail = s->tx_tail[ring_idx];
    unsigned guard = 0;

    if (!desc_base || !ndesc || ndesc > 4096 || head >= ndesc)
        return;

    if (ring_idx == 2) {
        /* FW_SCATTER uses 0xee without MCU txd; only advance DMA index */
        s->tx_tail[ring_idx] = head;
        wmac_reg_set(s, ring_addr + 0xc, head);
        return;
    }

    while (tail != head && guard++ < ndesc) {
        wmac_process_tx_desc(s, desc_base, tail, ndesc);
        tail = (tail + 1) % ndesc;
    }
    s->tx_tail[ring_idx] = tail;
    wmac_reg_set(s, ring_addr + 0xc, head);
}

static void wmac_store(Mt7981WmacState *s, hwaddr abs_addr, uint32_t val)
{
    static const hwaddr rings[3] = {
        WMAC_MCUQ_WM_RING, WMAC_MCUQ_WA_RING, WMAC_MCUQ_FWDL_RING
    };

    if (abs_addr == 0x24204 || abs_addr == 0x28204) {
        s->int_mask = val;
        wmac_update_irq(s);
        return;
    }
    if (abs_addr == 0x24200 || abs_addr == 0x28200) {
        s->int_pending &= ~val;
        wmac_update_irq(s);
        return;
    }
    if (abs_addr >= WMAC_RXQ_MCU_RING && abs_addr < WMAC_RXQ_MCU_RING + 0x10 &&
        abs_addr == WMAC_RXQ_MCU_RING) {
        s->rx_tail = 0;
    }
    for (int i = 0; i < 3; i++) {
        hwaddr base = rings[i];
        if (abs_addr < base || abs_addr >= base + 0x10)
            continue;
        if (abs_addr == base) {
            s->tx_tail[i] = 0;
        } else if (abs_addr == base + 8) {
            wmac_tx_kick(s, i, base);
        }
    }
}


static uint32_t wmac_read4(Mt7981WmacState *s, hwaddr off)
{
    if (off == 0x60010 || off == 0x60020) {
        return 0;
    }
    if (off == 0x24200 || off == 0x28200) {
        return s->int_pending;
    }
    if (off == 0x24204 || off == 0x28204) {
        return s->int_mask;
    }
    if (off == 0x600f0) {
        return s->fw_state & 7;
    }
    return (uint32_t)(uintptr_t)g_hash_table_lookup(
        s->regs, (gpointer)(uintptr_t)off);
}

static void wmac_write4(Mt7981WmacState *s, hwaddr off, uint32_t val)
{
    g_hash_table_insert(s->regs, (gpointer)(uintptr_t)off,
                        (gpointer)(uintptr_t)val);
    wmac_store(s, off, val);
}

static uint64_t wmac_read(void *opaque, hwaddr addr, unsigned size)
{
    Mt7981WmacState *s = opaque;

    if (size == 8) {
        return wmac_read4(s, addr) |
               ((uint64_t)wmac_read4(s, addr + 4) << 32);
    }
    return wmac_read4(s, addr);
}

static void wmac_write(void *opaque, hwaddr addr, uint64_t val, unsigned size)
{
    Mt7981WmacState *s = opaque;

    if (size == 8) {
        wmac_write4(s, addr, (uint32_t)val);
        wmac_write4(s, addr + 4, (uint32_t)(val >> 32));
    } else {
        wmac_write4(s, addr, (uint32_t)val);
    }
}

static const MemoryRegionOps wmac_ops = {
    .read = wmac_read,
    .write = wmac_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 8,
    .impl.min_access_size = 1,
    .impl.max_access_size = 8,
};

static void mt7981_wmac_realize(DeviceState *dev, Error **errp)
{
    Mt7981WmacState *s = MT7981_WMAC(dev);

    s->regs = g_hash_table_new(g_direct_hash, g_direct_equal);
    s->fw_state = 1;
    memory_region_init_io(&s->mmio, OBJECT(s), &wmac_ops, s,
                          "mt7981-wmac", 0x70000);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->mmio);
    sysbus_init_irq(SYS_BUS_DEVICE(s), &s->irq);
}

static void mt7981_wmac_class_init(ObjectClass *oc, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(oc);

    dc->realize = mt7981_wmac_realize;
    dc->desc = "MediaTek MT7981 WMAC/mt7915 MCU model";
}

static const TypeInfo mt7981_wmac_info = {
    .name = TYPE_MT7981_WMAC,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(Mt7981WmacState),
    .class_init = mt7981_wmac_class_init,
};

static void mt7981_wmac_register_types(void)
{
    type_register_static(&mt7981_wmac_info);
}

type_init(mt7981_wmac_register_types)
