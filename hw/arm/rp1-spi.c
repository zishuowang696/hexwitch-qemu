/*
 * RP1 SPI (Synopsys DW APB SSI) register model
 *
 * Keeps the controller register set with fixed version/status/FIFO
 * state so Linux's dw_spi_mmio driver can probe. Actual SPI transfers,
 * DMA and interrupts are not modelled.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "hw/arm/rp1-spi.h"

#define RPI_SPI_CTRLR0  0x00
#define RPI_SPI_SSIENR  0x08
#define RPI_SPI_SER     0x10
#define RPI_SPI_TXFTLR  0x18
#define RPI_SPI_RXFTLR  0x1c
#define RPI_SPI_TXFLR   0x20
#define RPI_SPI_RXFLR   0x24
#define RPI_SPI_SR      0x28
#define RPI_SPI_ISR     0x30
#define RPI_SPI_RISR    0x34
#define RPI_SPI_ICR     0x48
#define RPI_SPI_VERSION 0x5c
#define RPI_SPI_DR      0x60

#define RPI_SPI_VERSION_VALUE 0x3330322a /* "3.02a" */

static uint64_t rp1_spi_read(void *opaque, hwaddr addr, unsigned size)
{
    Rp1SpiState *s = opaque;

    if (size != 4 || addr + 4 > RP1_SPI_WINDOW_SIZE || (addr & 3)) {
        return 0;
    }
    switch (addr) {
    case RPI_SPI_TXFLR:
    case RPI_SPI_RXFLR:
    case RPI_SPI_ISR:
    case RPI_SPI_RISR:
        return 0;
    case RPI_SPI_SR:
        /* TX FIFO not full and empty; RX FIFO empty. */
        return 0x6;
    case RPI_SPI_VERSION:
        return RPI_SPI_VERSION_VALUE;
    case RPI_SPI_DR:
        return s->regs[addr / 4];
    default:
        return s->regs[addr / 4];
    }
}

static void rp1_spi_write(void *opaque, hwaddr addr, uint64_t value,
                          unsigned size)
{
    Rp1SpiState *s = opaque;
    uint32_t val = value;

    if (size != 4 || addr + 4 > RP1_SPI_WINDOW_SIZE || (addr & 3)) {
        return;
    }
    switch (addr) {
    case RPI_SPI_ICR:
        s->regs[addr / 4] = 0;
        break;
    case RPI_SPI_TXFTLR:
        s->regs[addr / 4] = val;
        break;
    case RPI_SPI_TXFLR:
    case RPI_SPI_RXFLR:
    case RPI_SPI_SR:
    case RPI_SPI_ISR:
    case RPI_SPI_RISR:
    case RPI_SPI_VERSION:
        break;
    case RPI_SPI_DR:
        s->regs[addr / 4] = val & 0xffff;
        break;
    default:
        s->regs[addr / 4] = val;
        break;
    }
}

static const MemoryRegionOps rp1_spi_ops = {
    .read = rp1_spi_read,
    .write = rp1_spi_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

static void rp1_spi_realize(DeviceState *dev, Error **errp)
{
    Rp1SpiState *s = RP1_SPI(dev);

    memory_region_init_io(&s->mmio, OBJECT(s), &rp1_spi_ops, s,
                          "rp1-spi", RP1_SPI_WINDOW_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->mmio);
}

static void rp1_spi_class_init(ObjectClass *oc, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(oc);

    dc->realize = rp1_spi_realize;
    dc->desc = "Raspberry Pi RP1 SPI controller register model";
}

static const TypeInfo rp1_spi_info = {
    .name = TYPE_RP1_SPI,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(Rp1SpiState),
    .class_init = rp1_spi_class_init,
};

static void rp1_spi_register_types(void)
{
    type_register_static(&rp1_spi_info);
}

type_init(rp1_spi_register_types)
