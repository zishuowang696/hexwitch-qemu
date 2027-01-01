/*
 * Broadcom BCM2712 RNG200 model
 *
 * Provides the register subset used by the Linux iproc-rng200 driver on
 * BCM2711/BCM2712: enable/reset controls, warm-up bit counter and FIFO data.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "qemu/units.h"
#include "qemu/timer.h"
#include "hw/arm/bcm2712-rng.h"

#define RNG_CTRL                0x00
#define RNG_SOFT_RESET          0x04
#define RNG_RBG_SOFT_RESET      0x08
#define RNG_TOTAL_BIT_COUNT     0x0c
#define RNG_TOTAL_BIT_THRESHOLD 0x10
#define RNG_INT_STATUS          0x18
#define RNG_INT_ENABLE          0x1c
#define RNG_FIFO_DATA           0x20
#define RNG_FIFO_COUNT          0x24

#define RNG_CTRL_ENABLE         0x00001fff
#define RNG_FIFO_COUNT_MASK     0x000000ff
#define RNG_FIFO_THRESHOLD_SHIFT 8

static uint32_t rng_next_word(Bcm2712RngState *s)
{
    uint32_t x = s->rng_state ? s->rng_state : 0x9e3779b9u;

    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    s->rng_state = x;
    return x;
}

static uint64_t bcm2712_rng_read(void *opaque, hwaddr addr, unsigned size)
{
    Bcm2712RngState *s = opaque;

    switch (addr) {
    case RNG_CTRL:
        return s->ctrl;
    case RNG_SOFT_RESET:
    case RNG_RBG_SOFT_RESET:
        return 0;
    case RNG_TOTAL_BIT_COUNT:
        return s->total_bits;
    case RNG_TOTAL_BIT_THRESHOLD:
        return s->threshold;
    case RNG_INT_STATUS:
        return s->int_status;
    case RNG_INT_ENABLE:
        return s->int_enable;
    case RNG_FIFO_DATA:
        return rng_next_word(s);
    case RNG_FIFO_COUNT:
        return (s->ctrl & RNG_CTRL_ENABLE) ? s->fifo_count : 0;
    default:
        return 0;
    }
}

static void bcm2712_rng_write(void *opaque, hwaddr addr, uint64_t val,
                              unsigned size)
{
    Bcm2712RngState *s = opaque;

    switch (addr) {
    case RNG_CTRL:
        s->ctrl = (uint32_t)val;
        if (s->ctrl & RNG_CTRL_ENABLE) {
            s->total_bits = 0x100000;
            s->fifo_count = 16;
        }
        break;
    case RNG_SOFT_RESET:
    case RNG_RBG_SOFT_RESET:
        if (val & 1) {
            s->fifo_count = 0;
            s->total_bits = 0;
        }
        break;
    case RNG_TOTAL_BIT_THRESHOLD:
        s->threshold = (uint32_t)val;
        break;
    case RNG_INT_STATUS:
        s->int_status &= ~(uint32_t)val;
        break;
    case RNG_INT_ENABLE:
        s->int_enable = (uint32_t)val;
        break;
    case RNG_FIFO_COUNT:
        s->fifo_count = (uint32_t)val & RNG_FIFO_COUNT_MASK;
        if (!s->fifo_count) {
            s->fifo_count = ((uint32_t)val >> RNG_FIFO_THRESHOLD_SHIFT) &
                            RNG_FIFO_COUNT_MASK;
        }
        if (s->fifo_count < 16) {
            s->fifo_count = 16;
        }
        break;
    default:
        break;
    }
}

static const MemoryRegionOps bcm2712_rng_ops = {
    .read = bcm2712_rng_read,
    .write = bcm2712_rng_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 4,
};

static void bcm2712_rng_realize(DeviceState *dev, Error **errp)
{
    Bcm2712RngState *s = BCM2712_RNG(dev);

    s->rng_state = (uint32_t)qemu_clock_get_ns(QEMU_CLOCK_VIRTUAL) ^
                   (uint32_t)(uintptr_t)s;
    memory_region_init_io(&s->mmio, OBJECT(s), &bcm2712_rng_ops, s,
                          "bcm2712-rng", 0x28);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->mmio);
}

static void bcm2712_rng_class_init(ObjectClass *oc, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(oc);

    dc->realize = bcm2712_rng_realize;
    dc->desc = "Broadcom BCM2712 RNG200";
}

static const TypeInfo bcm2712_rng_info = {
    .name = TYPE_BCM2712_RNG,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(Bcm2712RngState),
    .class_init = bcm2712_rng_class_init,
};

static void bcm2712_rng_register_types(void)
{
    type_register_static(&bcm2712_rng_info);
}

type_init(bcm2712_rng_register_types)
