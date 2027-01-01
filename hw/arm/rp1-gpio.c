/*
 * RP1 GPIO/pinctrl register model
 *
 * Models the three register windows of the RP1 GPIO/pinctrl block:
 *   +0x0000 GPIO control (3 banks at +0x0000/+0x4000/+0x8000)
 *   +0x0000 RIO input/output (same bank layout)
 *   +0x0000 PADS pin configuration (same bank layout)
 *
 * The model keeps register state and implements RIO output/direction
 * set/clear semantics so Linux's pinctrl-rp1 driver can probe and use
 * GPIO lines. External pad input changes and GPIO interrupts are not
 * modelled yet.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "qemu/units.h"
#include "hw/arm/rp1-gpio.h"

static unsigned rp1_bank(unsigned off)
{
    return (off >> 14) & 3u;
}

static bool rp1_gpio_read_word(void *opaque, hwaddr addr, uint32_t *val,
                               uint32_t *regs, size_t nregs)
{
    if (addr & 3 || addr + 4 > nregs * 4) {
        *val = 0;
        return false;
    }
    *val = regs[addr / 4];
    return true;
}

static void rp1_gpio_write_word(hwaddr addr, uint32_t val,
                                uint32_t *regs, size_t nregs)
{
    if (addr & 3 || addr + 4 > nregs * 4) {
        return;
    }
    regs[addr / 4] = val;
}

static uint64_t rp1_gpio_mmio_read(void *opaque, hwaddr addr, unsigned size)
{
    Rp1GpioState *s = opaque;
    uint32_t val;

    if (size != 4) {
        return 0;
    }
    rp1_gpio_read_word(opaque, addr, &val, s->gpio_regs,
                       ARRAY_SIZE(s->gpio_regs));
    return val;
}

static void rp1_gpio_mmio_write(void *opaque, hwaddr addr, uint64_t value,
                                unsigned size)
{
    Rp1GpioState *s = opaque;

    if (size != 4) {
        return;
    }
    rp1_gpio_write_word(addr, value, s->gpio_regs, ARRAY_SIZE(s->gpio_regs));
}

static const MemoryRegionOps rp1_gpio_ops = {
    .read = rp1_gpio_mmio_read,
    .write = rp1_gpio_mmio_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

static uint64_t rp1_rio_mmio_read(void *opaque, hwaddr addr, unsigned size)
{
    Rp1GpioState *s = opaque;
    unsigned bank = rp1_bank(addr);
    uint32_t val;

    if (size != 4 || bank >= RP1_GPIO_BANKS) {
        return 0;
    }
    switch (addr & 0x3fff) {
    case 0x0004:
        return s->rio_oe[bank];
    case 0x0008:
        return s->rio_out[bank];
    default:
        break;
    }
    rp1_gpio_read_word(opaque, addr, &val, s->rio_regs,
                       ARRAY_SIZE(s->rio_regs));
    return val;
}

static void rp1_rio_mmio_write(void *opaque, hwaddr addr, uint64_t value,
                               unsigned size)
{
    Rp1GpioState *s = opaque;
    unsigned bank = rp1_bank(addr);
    uint32_t val = (uint32_t)value;

    if (size != 4 || bank >= RP1_GPIO_BANKS) {
        return;
    }
    switch (addr & 0x3fff) {
    case 0x0004:
        s->rio_oe[bank] = val;
        break;
    case 0x2000:
        s->rio_out[bank] |= val;
        break;
    case 0x3000:
        s->rio_out[bank] &= ~val;
        break;
    case 0x2004:
        s->rio_oe[bank] |= val;
        break;
    case 0x3004:
        s->rio_oe[bank] &= ~val;
        break;
    default:
        break;
    }
    rp1_gpio_write_word(addr, val, s->rio_regs, ARRAY_SIZE(s->rio_regs));
}

static const MemoryRegionOps rp1_rio_ops = {
    .read = rp1_rio_mmio_read,
    .write = rp1_rio_mmio_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

static uint64_t rp1_pads_mmio_read(void *opaque, hwaddr addr, unsigned size)
{
    Rp1GpioState *s = opaque;
    uint32_t val;

    if (size != 4) {
        return 0;
    }
    rp1_gpio_read_word(opaque, addr, &val, s->pads_regs,
                       ARRAY_SIZE(s->pads_regs));
    return val;
}

static void rp1_pads_mmio_write(void *opaque, hwaddr addr, uint64_t value,
                                unsigned size)
{
    Rp1GpioState *s = opaque;

    if (size != 4) {
        return;
    }
    rp1_gpio_write_word(addr, value, s->pads_regs, ARRAY_SIZE(s->pads_regs));
}

static const MemoryRegionOps rp1_pads_ops = {
    .read = rp1_pads_mmio_read,
    .write = rp1_pads_mmio_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

static void rp1_gpio_realize(DeviceState *dev, Error **errp)
{
    Rp1GpioState *s = RP1_GPIO(dev);
    int i;

    for (i = 0; i < 28; i++) {
        s->gpio_regs[(i * 8 + 4) / 4] = 5; /* FUNCSEL_GPIO */
    }
    for (i = 0; i < 6; i++) {
        s->gpio_regs[(0x4000 + i * 8 + 4) / 4] = 5;
    }
    for (i = 0; i < 20; i++) {
        s->gpio_regs[(0x8000 + i * 8 + 4) / 4] = 5;
    }

    memory_region_init_io(&s->gpio_mmio, OBJECT(s), &rp1_gpio_ops, s,
                          "rp1-gpio.ctrl", RP1_GPIO_WINDOW_SIZE);
    memory_region_init_io(&s->rio_mmio, OBJECT(s), &rp1_rio_ops, s,
                          "rp1-gpio.rio", RP1_GPIO_WINDOW_SIZE);
    memory_region_init_io(&s->pads_mmio, OBJECT(s), &rp1_pads_ops, s,
                          "rp1-gpio.pads", RP1_GPIO_WINDOW_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->gpio_mmio);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->rio_mmio);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->pads_mmio);
    for (i = 0; i < RP1_GPIO_BANKS; i++) {
        sysbus_init_irq(SYS_BUS_DEVICE(s), &s->irq[i]);
    }
}

static void rp1_gpio_class_init(ObjectClass *oc, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(oc);

    dc->realize = rp1_gpio_realize;
    dc->desc = "Raspberry Pi RP1 GPIO/pinctrl register model";
}

static const TypeInfo rp1_gpio_info = {
    .name = TYPE_RP1_GPIO,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(Rp1GpioState),
    .class_init = rp1_gpio_class_init,
};

static void rp1_gpio_register_types(void)
{
    type_register_static(&rp1_gpio_info);
}

type_init(rp1_gpio_register_types)
