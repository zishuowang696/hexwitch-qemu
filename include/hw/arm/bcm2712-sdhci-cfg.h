/*
 * BCM2712 SDHCI config stub
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef HW_ARM_BCM2712_SDHCI_CFG_H
#define HW_ARM_BCM2712_SDHCI_CFG_H

#include "hw/core/sysbus.h"
#include "hw/core/qdev.h"
#include "qom/object.h"

#define TYPE_BCM2712_SDHCI_CFG "bcm2712-sdhci-cfg"
OBJECT_DECLARE_SIMPLE_TYPE(Bcm2712SdhciCfgState, BCM2712_SDHCI_CFG)

struct Bcm2712SdhciCfgState {
    SysBusDevice parent_obj;
    MemoryRegion mmio;
};

#endif
