/*
 * RP1 PWM register model
 *
 * Models the register window of one RP1 PWM block (4 channels).
 * The block keeps channel control/range/duty and global control state;
 * waveform generation and pin output are not modelled.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "hw/arm/rp1-pwm.h"

static uint64_t rp1_pwm_read(void *opaque, hwaddr addr, unsigned size)
{
    Rp1PwmState *s = opaque;

    if (size != 4 || addr + 4 > RP1_PWM_WINDOW_SIZE || (addr & 3)) {
        return 0;
    }
    return s->regs[addr / 4];
}

static void rp1_pwm_write(void *opaque, hwaddr addr, uint64_t value,
                          unsigned size)
{
    Rp1PwmState *s = opaque;
    uint32_t val = value;

    if (size != 4 || addr + 4 > RP1_PWM_WINDOW_SIZE || (addr & 3)) {
        return;
    }
    if (addr == 0x000) {
        /* SET_UPDATE is self-clearing. */
        val &= ~BIT(31);
    }
    s->regs[addr / 4] = val;
}

static const MemoryRegionOps rp1_pwm_ops = {
    .read = rp1_pwm_read,
    .write = rp1_pwm_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

static void rp1_pwm_realize(DeviceState *dev, Error **errp)
{
    Rp1PwmState *s = RP1_PWM(dev);

    memory_region_init_io(&s->mmio, OBJECT(s), &rp1_pwm_ops, s,
                          "rp1-pwm", RP1_PWM_WINDOW_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->mmio);
}

static void rp1_pwm_class_init(ObjectClass *oc, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(oc);

    dc->realize = rp1_pwm_realize;
    dc->desc = "Raspberry Pi RP1 PWM register model";
}

static const TypeInfo rp1_pwm_info = {
    .name = TYPE_RP1_PWM,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(Rp1PwmState),
    .class_init = rp1_pwm_class_init,
};

static void rp1_pwm_register_types(void)
{
    type_register_static(&rp1_pwm_info);
}

type_init(rp1_pwm_register_types)
