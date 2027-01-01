/*
 * Minimal RP1 PCIe endpoint stub
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef HW_ARM_RP1_PCIE_H
#define HW_ARM_RP1_PCIE_H

#include "hw/pci/pci_device.h"
#include "qom/object.h"

#define TYPE_RP1_PCIE "rp1-pcie"
OBJECT_DECLARE_SIMPLE_TYPE(Rp1PcieState, RP1_PCIE)

#define RP1_PCIE_BAR0_SIZE 0x1000
#define RP1_PCIE_BAR1_SIZE 0x100000

struct Rp1PcieState {
    PCIDevice parent_obj;
    MemoryRegion bar0;
    MemoryRegion bar1;
};

#endif
