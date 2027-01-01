/*
 * MediaTek MT7981/MT7986/MT7988 SoC integration registers
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef HW_ARM_MT7981_SOC_H
#define HW_ARM_MT7981_SOC_H

#include "hw/core/sysbus.h"
#include "hw/core/qdev.h"
#include "qom/object.h"

#define TYPE_MT7981_SOC "mt7981-soc"
OBJECT_DECLARE_SIMPLE_TYPE(Mt7981SocState, MT7981_SOC)

struct Mt7981SocState {
    SysBusDevice parent_obj;
    MemoryRegion pad_mmio;
    MemoryRegion chipid_mmio;
    GHashTable *regs;
    uint32_t trng_state;
    uint64_t cpu_mpidr[4];
    uint32_t cpu_entry[4];
    bool cpu_started[4];
    bool is_mt7988;
    uint32_t chip_id;
};

void mt7981_soc_set_cpu_mpidr(Mt7981SocState *s, unsigned int cpu,
                              uint64_t mpidr);

#endif
