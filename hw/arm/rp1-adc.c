/*
 * RP1 ADC register model
 *
 * Models the RP1 ADC control/result/FIFO registers and the SET/CLR
 * alias windows used by Linux's rp1-adc driver. Conversion requests
 * complete immediately with fixed sample values for the four inputs
 * and the temperature channel; FIFO/DMA interrupts are not modelled.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "hw/arm/rp1-adc.h"

#define RPI_ADC_CS_EN         BIT(0)
#define RPI_ADC_CS_TS_EN      BIT(1)
#define RPI_ADC_CS_START_ONCE BIT(2)
#define RPI_ADC_CS_START_MANY BIT(3)
#define RPI_ADC_CS_READY      BIT(8)
#define RPI_ADC_CS_AINSEL_SHIFT 12

static uint32_t rp1_adc_cs_value(Rp1AdcState *s)
{
    uint32_t cs = s->cs & ~(RPI_ADC_CS_START_ONCE |
                            RPI_ADC_CS_START_MANY | RPI_ADC_CS_READY);

    if (s->cs & RPI_ADC_CS_EN) {
        cs |= RPI_ADC_CS_READY;
    }
    return cs;
}

static uint32_t rp1_adc_sample(unsigned channel)
{
    static const uint32_t inputs[] = { 0x800, 0x400, 0x200, 0x100 };

    if (channel < ARRAY_SIZE(inputs)) {
        return inputs[channel];
    }
    if (channel == 4) {
        /* 3.3 V reference: 876 is ~0.706 V, giving 27 C. */
        return 876;
    }
    return 0;
}

static void rp1_adc_start_conversion(Rp1AdcState *s)
{
    unsigned channel = (s->cs >> RPI_ADC_CS_AINSEL_SHIFT) & 7;

    s->result = rp1_adc_sample(channel);
    s->cs &= ~(RPI_ADC_CS_START_ONCE | RPI_ADC_CS_START_MANY);
}

static uint32_t rp1_adc_reg_read(Rp1AdcState *s, unsigned off)
{
    switch (off) {
    case 0x00:
        return rp1_adc_cs_value(s);
    case 0x04:
        return s->result;
    case 0x08:
        return s->fcs | 0x100; /* FIFO empty */
    case 0x0c:
        return s->fifo;
    case 0x10:
        return s->div;
    case 0x14:
        return s->intr;
    case 0x18:
        return s->inte;
    case 0x1c:
        return s->intf;
    case 0x20:
        return s->ints;
    default:
        return 0;
    }
}

static void rp1_adc_reg_write(Rp1AdcState *s, unsigned off, uint32_t val,
                              unsigned op)
{
    if (op == 2) {
        goto do_set;
    } else if (op == 3) {
        goto do_clear;
    }

    switch (off) {
    case 0x00:
        s->cs = val;
        if (val & (RPI_ADC_CS_START_ONCE | RPI_ADC_CS_START_MANY)) {
            rp1_adc_start_conversion(s);
        }
        break;
    case 0x04:
        break;
    case 0x08:
        s->fcs = val;
        break;
    case 0x0c:
        s->fifo = val;
        break;
    case 0x10:
        s->div = val;
        break;
    case 0x14:
        s->intr = val;
        break;
    case 0x18:
        s->inte = val;
        break;
    case 0x1c:
        s->intf &= ~val;
        break;
    case 0x20:
        s->ints &= ~val;
        break;
    default:
        break;
    }
    return;

do_set:
    switch (off) {
    case 0x00:
        s->cs |= val;
        if (val & RPI_ADC_CS_TS_EN) {
            s->temp_en = true;
        }
        if (val & (RPI_ADC_CS_START_ONCE | RPI_ADC_CS_START_MANY)) {
            rp1_adc_start_conversion(s);
        }
        break;
    case 0x14:
        s->intr |= val;
        break;
    case 0x18:
        s->inte |= val;
        break;
    default:
        break;
    }
    return;

do_clear:
    switch (off) {
    case 0x00:
        s->cs &= ~val;
        if (val & RPI_ADC_CS_TS_EN) {
            s->temp_en = false;
        }
        break;
    case 0x14:
        s->intr &= ~val;
        break;
    case 0x18:
        s->inte &= ~val;
        break;
    default:
        break;
    }
}

static uint64_t rp1_adc_read(void *opaque, hwaddr addr, unsigned size)
{
    Rp1AdcState *s = opaque;

    if (size != 4 || addr + 4 > RP1_ADC_WINDOW_SIZE || (addr & 3)) {
        return 0;
    }
    return rp1_adc_reg_read(s, addr & 0x0fff);
}

static void rp1_adc_write(void *opaque, hwaddr addr, uint64_t value,
                          unsigned size)
{
    Rp1AdcState *s = opaque;
    unsigned op;

    if (size != 4 || addr + 4 > RP1_ADC_WINDOW_SIZE || (addr & 3)) {
        return;
    }
    op = (addr >> 12) & 3;
    rp1_adc_reg_write(s, addr & 0x0fff, value, op);
}

static const MemoryRegionOps rp1_adc_ops = {
    .read = rp1_adc_read,
    .write = rp1_adc_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

static void rp1_adc_realize(DeviceState *dev, Error **errp)
{
    Rp1AdcState *s = RP1_ADC(dev);

    memory_region_init_io(&s->mmio, OBJECT(s), &rp1_adc_ops, s,
                          "rp1-adc", RP1_ADC_WINDOW_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->mmio);
}

static void rp1_adc_class_init(ObjectClass *oc, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(oc);

    dc->realize = rp1_adc_realize;
    dc->desc = "Raspberry Pi RP1 ADC register model";
}

static const TypeInfo rp1_adc_info = {
    .name = TYPE_RP1_ADC,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(Rp1AdcState),
    .class_init = rp1_adc_class_init,
};

static void rp1_adc_register_types(void)
{
    type_register_static(&rp1_adc_info);
}

type_init(rp1_adc_register_types)
