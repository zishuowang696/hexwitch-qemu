/*
 * MediaTek MT7981 I2C controller model
 *
 * The controller is driven by the main register window and a separate
 * DMA window at 0x10217080. Linux programs DMA buffer addresses, lengths
 * and a start bit, then waits for the completion interrupt.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "hw/arm/mt7981-i2c.h"
#include "system/address-spaces.h"

static uint64_t reg_get(const uint8_t *regs, hwaddr addr, unsigned size)
{
    uint64_t val = 0;
    unsigned i;

    for (i = 0; i < size; i++) {
        val |= (uint64_t)regs[addr + i] << (i * 8);
    }
    return val;
}

static void reg_put(uint8_t *regs, hwaddr addr, uint64_t val, unsigned size)
{
    unsigned i;

    for (i = 0; i < size; i++) {
        regs[addr + i] = (uint8_t)(val >> (i * 8));
    }
}

static uint16_t main_read16(Mt7981I2cState *s, hwaddr addr)
{
    return (uint16_t)reg_get(s->main_regs, addr, 2);
}

static void i2c_update_irq(Mt7981I2cState *s)
{
    qemu_set_irq(s->irq, s->status != 0);
}

static void mt7981_i2c_run_dma(Mt7981I2cState *s)
{
    uint64_t tx_addr = reg_get(s->dma_regs, 0x1c, 4) |
                       ((uint64_t)reg_get(s->dma_regs, 0x54, 4) << 32);
    uint64_t rx_addr = reg_get(s->dma_regs, 0x20, 4) |
                       ((uint64_t)reg_get(s->dma_regs, 0x58, 4) << 32);
    uint32_t tx_len = reg_get(s->dma_regs, 0x24, 4);
    uint32_t rx_len = reg_get(s->dma_regs, 0x28, 4);
    uint8_t addr = (main_read16(s, 0x94) >> 1) & 0x7f;
    uint8_t *tx = NULL;
    uint8_t *rx = NULL;
    bool ok = true;
    unsigned i;

    if (tx_len > 0x1000 || rx_len > 0x1000) {
        ok = false;
    }
    if (ok && tx_len) {
        tx = g_malloc(tx_len);
        if (address_space_read(&address_space_memory, tx_addr,
                               MEMTXATTRS_UNSPECIFIED, tx, tx_len) != MEMTX_OK) {
            ok = false;
        }
    }
    if (ok && rx_len) {
        rx = g_malloc0(rx_len);
    }

    if (ok && tx_len) {
        if (i2c_start_send(s->bus, addr) != 0) {
            ok = false;
        }
        for (i = 0; ok && i < tx_len; i++) {
            if (i2c_send(s->bus, tx[i]) != 0) {
                ok = false;
            }
        }
    }
    if (ok && rx_len) {
        if (i2c_start_recv(s->bus, addr) != 0) {
            ok = false;
        }
        for (i = 0; ok && i < rx_len; i++) {
            rx[i] = i2c_recv(s->bus);
        }
    }
    i2c_end_transfer(s->bus);

    if (ok && rx_len) {
        if (address_space_write(&address_space_memory, rx_addr,
                                MEMTXATTRS_UNSPECIFIED, rx, rx_len) != MEMTX_OK) {
            ok = false;
        }
    }

    g_free(tx);
    g_free(rx);
    s->status = ok ? 0x1 : 0x2;
    i2c_update_irq(s);
}

static uint64_t mt7981_i2c_main_read(void *opaque, hwaddr addr, unsigned size)
{
    Mt7981I2cState *s = opaque;

    if (addr + size > sizeof(s->main_regs)) {
        return 0;
    }
    if (addr == 0x0c) {
        return s->status;
    }
    return reg_get(s->main_regs, addr, size);
}

static void mt7981_i2c_main_write(void *opaque, hwaddr addr, uint64_t val,
                                  unsigned size)
{
    Mt7981I2cState *s = opaque;

    if (addr + size > sizeof(s->main_regs)) {
        return;
    }
    if (addr == 0x0c) {
        s->status &= ~(uint16_t)val;
        i2c_update_irq(s);
        return;
    }
    reg_put(s->main_regs, addr, val, size);
}

static const MemoryRegionOps mt7981_i2c_main_ops = {
    .read = mt7981_i2c_main_read,
    .write = mt7981_i2c_main_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 4,
};

static uint64_t mt7981_i2c_dma_read(void *opaque, hwaddr addr, unsigned size)
{
    Mt7981I2cState *s = opaque;

    if (addr + size > sizeof(s->dma_regs)) {
        return 0;
    }
    return reg_get(s->dma_regs, addr, size);
}

static void mt7981_i2c_dma_write(void *opaque, hwaddr addr, uint64_t val,
                                 unsigned size)
{
    Mt7981I2cState *s = opaque;

    if (addr + size > sizeof(s->dma_regs)) {
        return;
    }
    reg_put(s->dma_regs, addr, val, size);
    if (addr == 0x08 && (val & 1)) {
        mt7981_i2c_run_dma(s);
    } else if (addr == 0x0c && (val & 2)) {
        s->status = 0;
        i2c_update_irq(s);
    }
}

static const MemoryRegionOps mt7981_i2c_dma_ops = {
    .read = mt7981_i2c_dma_read,
    .write = mt7981_i2c_dma_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 4,
};

static void mt7981_i2c_realize(DeviceState *dev, Error **errp)
{
    Mt7981I2cState *s = MT7981_I2C(dev);

    s->bus = i2c_init_bus(dev, "i2c");
    sysbus_init_irq(SYS_BUS_DEVICE(dev), &s->irq);
    memory_region_init_io(&s->main_mmio, OBJECT(s), &mt7981_i2c_main_ops, s,
                          "mt7981-i2c.main", sizeof(s->main_regs));
    memory_region_init_io(&s->dma_mmio, OBJECT(s), &mt7981_i2c_dma_ops, s,
                          "mt7981-i2c.dma", sizeof(s->dma_regs));
    sysbus_init_mmio(SYS_BUS_DEVICE(dev), &s->main_mmio);
    sysbus_init_mmio(SYS_BUS_DEVICE(dev), &s->dma_mmio);
}

static void mt7981_i2c_class_init(ObjectClass *oc, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(oc);

    dc->realize = mt7981_i2c_realize;
    dc->desc = "MediaTek MT7981 I2C controller";
}

static const TypeInfo mt7981_i2c_info = {
    .name = TYPE_MT7981_I2C,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(Mt7981I2cState),
    .class_init = mt7981_i2c_class_init,
};

static void mt7981_i2c_register_types(void)
{
    type_register_static(&mt7981_i2c_info);
}

type_init(mt7981_i2c_register_types)

I2CBus *mt7981_i2c_get_bus(Mt7981I2cState *s)
{
    return s->bus;
}
