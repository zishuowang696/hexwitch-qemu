/*
 * Minimal RP1 PCIe endpoint stub
 *
 * Exposes a Raspberry Pi RP1 C0 PCI function with two memory BARs so
 * Linux can enumerate the RP1 PCIe device. BAR0 holds a small control
 * register stub; BAR1 exposes the SYSINFO chip ID/platform registers
 * and otherwise reads as zero. MSI-X, clk/reset and RP1 MFD child
 * devices are intentionally not modelled.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "hw/arm/rp1-pcie.h"
#include "hw/pci/pci.h"
#include "qemu/module.h"

#define RP1_PCI_VENDOR_ID_RPI 0x1de4
#define RP1_PCI_DEVICE_ID_C0  0x0001
#define RP1_PCI_REVISION_C0   2
#define RP1_CHIP_ID_C0        0x20001927

#define RP1_BAR0_MAGIC        0x52503100 /* "RP1\0" */
#define RP1_BAR0_VERSION      0x00000001

static uint64_t rp1_pcie_bar0_read(void *opaque, hwaddr addr, unsigned size)
{
    switch (addr) {
    case 0x000:
        return RP1_BAR0_MAGIC;
    case 0x004:
        return RP1_BAR0_VERSION;
    case 0x100:
        return 0;
    default:
        return 0;
    }
}

static void rp1_pcie_bar0_write(void *opaque, hwaddr addr, uint64_t value,
                                unsigned size)
{
    /* Register stub: writes are discarded. */
}

static const MemoryRegionOps rp1_pcie_bar0_ops = {
    .read = rp1_pcie_bar0_read,
    .write = rp1_pcie_bar0_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

static uint64_t rp1_pcie_bar1_read(void *opaque, hwaddr addr, unsigned size)
{
    switch (addr) {
    case 0x000:
        return RP1_CHIP_ID_C0;
    case 0x004:
        return 0; /* platform: ASIC */
    default:
        return 0;
    }
}

static void rp1_pcie_bar1_write(void *opaque, hwaddr addr, uint64_t value,
                                unsigned size)
{
    /* Register stub: writes are discarded. */
}

static const MemoryRegionOps rp1_pcie_bar1_ops = {
    .read = rp1_pcie_bar1_read,
    .write = rp1_pcie_bar1_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 4,
    .valid.max_access_size = 4,
};

static void rp1_pcie_realize(PCIDevice *dev, Error **errp)
{
    Rp1PcieState *s = RP1_PCIE(dev);

    memory_region_init_io(&s->bar0, OBJECT(s), &rp1_pcie_bar0_ops, s,
                          "rp1-pcie-bar0", RP1_PCIE_BAR0_SIZE);
    memory_region_init_io(&s->bar1, OBJECT(s), &rp1_pcie_bar1_ops, s,
                          "rp1-pcie-bar1", RP1_PCIE_BAR1_SIZE);
    pci_register_bar(dev, 0, PCI_BASE_ADDRESS_SPACE_MEMORY, &s->bar0);
    pci_register_bar(dev, 1, PCI_BASE_ADDRESS_SPACE_MEMORY, &s->bar1);
}

static void rp1_pcie_class_init(ObjectClass *klass, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(klass);
    PCIDeviceClass *k = PCI_DEVICE_CLASS(klass);

    k->realize = rp1_pcie_realize;
    k->vendor_id = RP1_PCI_VENDOR_ID_RPI;
    k->device_id = RP1_PCI_DEVICE_ID_C0;
    k->revision = RP1_PCI_REVISION_C0;
    k->class_id = PCI_CLASS_OTHERS;
    dc->desc = "Raspberry Pi RP1 PCIe endpoint stub";
    set_bit(DEVICE_CATEGORY_MISC, dc->categories);
}

static const TypeInfo rp1_pcie_info = {
    .name = TYPE_RP1_PCIE,
    .parent = TYPE_PCI_DEVICE,
    .instance_size = sizeof(Rp1PcieState),
    .class_init = rp1_pcie_class_init,
    .interfaces = (const InterfaceInfo[]) {
        { INTERFACE_CONVENTIONAL_PCI_DEVICE },
        { },
    },
};

static void rp1_pcie_register_types(void)
{
    type_register_static(&rp1_pcie_info);
}

type_init(rp1_pcie_register_types)
