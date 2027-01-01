/*
 * NXP PCF8563 I2C RTC model
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "qemu/bcd.h"
#include "system/rtc.h"
#include "qemu/module.h"
#include "hw/arm/rtc-pcf8563.h"

static int pcf8563_event(I2CSlave *i2c, enum i2c_event event)
{
    Pcf8563State *s = PCF8563(i2c);

    if (event == I2C_START_SEND) {
        s->have_ptr = false;
    }
    return 0;
}

static int pcf8563_send(I2CSlave *i2c, uint8_t data)
{
    Pcf8563State *s = PCF8563(i2c);

    if (!s->have_ptr) {
        s->ptr = data & 0x0f;
        s->have_ptr = true;
    } else {
        s->regs[s->ptr] = data;
        s->ptr = (s->ptr + 1) & 0x0f;
    }
    return 0;
}

static uint8_t pcf8563_recv(I2CSlave *i2c)
{
    Pcf8563State *s = PCF8563(i2c);
    uint8_t val = s->regs[s->ptr];

    s->ptr = (s->ptr + 1) & 0x0f;
    return val;
}

static void pcf8563_init_time(Pcf8563State *s)
{
    struct tm tm;
    int year;

    qemu_get_timedate(&tm, -1);
    year = tm.tm_year + 1900;
    s->regs[0x00] = 0;
    s->regs[0x01] = 0;
    s->regs[0x02] = to_bcd(tm.tm_sec);
    s->regs[0x03] = to_bcd(tm.tm_min);
    s->regs[0x04] = to_bcd(tm.tm_hour);
    s->regs[0x05] = to_bcd(tm.tm_mday);
    s->regs[0x06] = tm.tm_wday & 0x07;
    s->regs[0x07] = to_bcd(tm.tm_mon + 1) | (year >= 2000 ? 0 : 0x80);
    s->regs[0x08] = to_bcd(year % 100);
}

static void pcf8563_realize(DeviceState *dev, Error **errp)
{
    Pcf8563State *s = PCF8563(dev);

    pcf8563_init_time(s);
}

static void pcf8563_class_init(ObjectClass *oc, const void *data)
{
    I2CSlaveClass *sc = I2C_SLAVE_CLASS(oc);
    DeviceClass *dc = DEVICE_CLASS(oc);

    dc->realize = pcf8563_realize;
    dc->desc = "NXP PCF8563 I2C RTC";
    sc->event = pcf8563_event;
    sc->send = pcf8563_send;
    sc->recv = pcf8563_recv;
}

static const TypeInfo pcf8563_info = {
    .name = TYPE_PCF8563,
    .parent = TYPE_I2C_SLAVE,
    .instance_size = sizeof(Pcf8563State),
    .class_init = pcf8563_class_init,
};

static void pcf8563_register_types(void)
{
    type_register_static(&pcf8563_info);
}

type_init(pcf8563_register_types)
