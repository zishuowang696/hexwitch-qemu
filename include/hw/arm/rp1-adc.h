/*
 * RP1 ADC register model
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef HW_ARM_RP1_ADC_H
#define HW_ARM_RP1_ADC_H

#include "hw/core/sysbus.h"
#include "qom/object.h"

#define TYPE_RP1_ADC "rp1-adc"
OBJECT_DECLARE_SIMPLE_TYPE(Rp1AdcState, RP1_ADC)

#define RP1_ADC_WINDOW_SIZE 0x4000

struct Rp1AdcState {
    SysBusDevice parent_obj;
    MemoryRegion mmio;
    uint32_t cs;
    uint32_t result;
    uint32_t fcs;
    uint32_t fifo;
    uint32_t div;
    uint32_t intr;
    uint32_t inte;
    uint32_t intf;
    uint32_t ints;
    bool temp_en;
};

#endif
