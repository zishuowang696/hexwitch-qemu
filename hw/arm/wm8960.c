/*
 * Wolfson WM8960 audio codec (I2C control port) model
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "qemu/module.h"
#include "hw/arm/wm8960.h"

/* Default register values from the Linux wm8960 driver. */
static const uint16_t wm8960_defaults[64] = {
    [0x00] = 0x00a7, [0x01] = 0x00a7, [0x02] = 0x0000, [0x03] = 0x0000,
    [0x04] = 0x0000, [0x05] = 0x0008, [0x06] = 0x0000, [0x07] = 0x000a,
    [0x08] = 0x01c0, [0x09] = 0x0000, [0x0a] = 0x00ff, [0x0b] = 0x00ff,
    [0x10] = 0x0000, [0x11] = 0x007b, [0x12] = 0x0100, [0x13] = 0x0032,
    [0x14] = 0x0000, [0x15] = 0x00c3, [0x16] = 0x00c3, [0x17] = 0x01c0,
    [0x18] = 0x0000, [0x19] = 0x0000, [0x1a] = 0x0000, [0x1b] = 0x0000,
    [0x1c] = 0x0000, [0x1d] = 0x0000,
    [0x20] = 0x0100, [0x21] = 0x0100, [0x22] = 0x0050,
    [0x25] = 0x0050, [0x26] = 0x0000, [0x27] = 0x0000, [0x28] = 0x0000,
    [0x29] = 0x0000, [0x2a] = 0x0040, [0x2b] = 0x0000, [0x2c] = 0x0000,
    [0x2d] = 0x0050, [0x2e] = 0x0050, [0x2f] = 0x0000, [0x30] = 0x0002,
    [0x31] = 0x0037, [0x33] = 0x0080, [0x34] = 0x0008, [0x35] = 0x0031,
    [0x36] = 0x0026, [0x37] = 0x00e9,
};

uint16_t wm8960_get_reg(Wm8960State *s, unsigned int reg)
{
    return reg < ARRAY_SIZE(s->regs) ? s->regs[reg] : 0;
}

static void wm8960_reset(Wm8960State *s)
{
    memcpy(s->regs, wm8960_defaults, sizeof(s->regs));
    s->first = 0;
    s->byte_idx = 0;
}

static int wm8960_event(I2CSlave *i2c, enum i2c_event event)
{
    Wm8960State *s = WM8960(i2c);

    switch (event) {
    case I2C_START_SEND:
        s->byte_idx = 0;
        break;
    case I2C_START_RECV:
        /* No read support on the 2-wire control interface. */
        return -1;
    case I2C_FINISH:
        s->byte_idx = 0;
        break;
    default:
        break;
    }
    return 0;
}

static int wm8960_send(I2CSlave *i2c, uint8_t data)
{
    Wm8960State *s = WM8960(i2c);

    if (s->byte_idx == 0) {
        s->first = data;
        s->byte_idx = 1;
        return 0;
    }
    if (s->byte_idx == 1) {
        unsigned int reg = (s->first >> 1) & 0x7f;
        uint16_t val = ((uint16_t)(s->first & 1) << 8) | data;

        if (reg == 0x0f) {
            /* Software reset: any write clears the register map. */
            wm8960_reset(s);
        } else if (reg < ARRAY_SIZE(s->regs)) {
            s->regs[reg] = val & 0x1ff;
        }
    }
    s->byte_idx = 2;
    return 0;
}

static uint8_t wm8960_recv(I2CSlave *i2c)
{
    return 0xff;
}

static void wm8960_realize(DeviceState *dev, Error **errp)
{
    Wm8960State *s = WM8960(dev);

    wm8960_reset(s);
}

static void wm8960_class_init(ObjectClass *oc, const void *data)
{
    I2CSlaveClass *sc = I2C_SLAVE_CLASS(oc);
    DeviceClass *dc = DEVICE_CLASS(oc);

    dc->realize = wm8960_realize;
    dc->desc = "Wolfson WM8960 audio codec";
    sc->event = wm8960_event;
    sc->send = wm8960_send;
    sc->recv = wm8960_recv;
}

static const TypeInfo wm8960_info = {
    .name = TYPE_WM8960,
    .parent = TYPE_I2C_SLAVE,
    .instance_size = sizeof(Wm8960State),
    .class_init = wm8960_class_init,
};

static void wm8960_register_types(void)
{
    type_register_static(&wm8960_info);
}

type_init(wm8960_register_types)
