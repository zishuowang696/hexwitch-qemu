/*
 * MediaTek MT7981 xHCI IPPC register block
 *
 * The standard xHCI host core is provided by QEMU's sysbus-xhci; this
 * device only models the MediaTek IPPC glue register page at 0x11203e00.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "qemu/units.h"
#include "qemu/bswap.h"
#include "hw/core/irq.h"
#include "hw/arm/mt7981-xhci.h"

static uint64_t xhci_read(void *opaque, hwaddr addr, unsigned size)
{
    Mt7981XhciState *s = opaque;
    uint8_t *regs = (uint8_t *)s->regs;
    uint64_t ret = 0;

    if (addr == 0x10) {
        return 0x1d01; /* IPPC IP_PW_STS1: clocks stable/resets inactive */
    }
    if (addr + size > sizeof(s->regs)) {
        size = addr < sizeof(s->regs) ? sizeof(s->regs) - addr : 0;
    }
    for (unsigned i = 0; i < size; i++) {
        ret |= ((uint64_t)regs[addr + i]) << (8 * i);
    }
    return ret;
}

static void xhci_write(void *opaque, hwaddr addr, uint64_t val, unsigned size)
{
    Mt7981XhciState *s = opaque;
    uint8_t *regs = (uint8_t *)s->regs;

    if (addr + size > sizeof(s->regs)) {
        return;
    }
    for (unsigned i = 0; i < size; i++) {
        regs[addr + i] = (uint8_t)(val >> (8 * i));
    }
}

static const MemoryRegionOps xhci_ops = {
    .read = xhci_read,
    .write = xhci_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 4,
    .impl.min_access_size = 1,
    .impl.max_access_size = 4,
};

static void mt7981_xhci_realize(DeviceState *dev, Error **errp)
{
    Mt7981XhciState *s = MT7981_XHCI(dev);

    memory_region_init_io(&s->mmio, OBJECT(s), &xhci_ops, s,
                          "mt7981-xhci-ippc", sizeof(s->regs));
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->mmio);
}

static void mt7981_xhci_class_init(ObjectClass *oc, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(oc);

    dc->realize = mt7981_xhci_realize;
    dc->desc = "MediaTek MT7981 xHCI IPPC register block";
}

static const TypeInfo mt7981_xhci_info = {
    .name = TYPE_MT7981_XHCI,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(Mt7981XhciState),
    .class_init = mt7981_xhci_class_init,
};

static void mt7981_xhci_register_types(void)
{
    type_register_static(&mt7981_xhci_info);
}

type_init(mt7981_xhci_register_types)
