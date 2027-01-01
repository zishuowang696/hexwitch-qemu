/*
 * MediaTek MT7981/MT7986 AFE (eTDM/I2S) audio controller model
 *
 * Registers and data flow follow the Linux mt7986-afe driver:
 *   - DL0 memif: linear ring buffer for playback
 *   - VUL0 memif: linear ring buffer for capture
 *   - ETDM OUT5/IN5: I2S framing configuration
 *   - AFE_IRQ0..2: period elapsed interrupts routed to the MCU
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef HW_ARM_MT7981_AFE_H
#define HW_ARM_MT7981_AFE_H

#include "hw/core/sysbus.h"
#include "hw/core/qdev.h"
#include "hw/core/irq.h"
#include "qemu/audio.h"
#include "qom/object.h"

#define TYPE_MT7981_AFE "mt7981-afe"
OBJECT_DECLARE_SIMPLE_TYPE(Mt7981AfeState, MT7981_AFE)

#define MT7981_AFE_MMIO_SIZE 0x9000
#define MT7981_AFE_NUM_REGS  (MT7981_AFE_MMIO_SIZE / 4)
#define MT7981_AFE_NUM_IRQS  3

struct Mt7981AfeState {
    SysBusDevice parent_obj;

    MemoryRegion mmio;
    qemu_irq irq;
    AudioBackend *audio_be;
    SWVoiceOut *voice_out;
    SWVoiceIn *voice_in;

    bool out_active;
    bool in_active;
    int out_irq;
    int in_irq;
    uint32_t out_freq;
    uint32_t in_freq;
    int out_channels;
    int in_channels;
    int out_sample_bytes;
    int in_sample_bytes;
    uint64_t out_base;
    uint64_t out_end;
    uint64_t in_base;
    uint64_t in_end;
    uint64_t out_cur;
    uint64_t in_cur;
    uint64_t out_period;
    uint64_t in_period;
    uint64_t out_acc;
    uint64_t in_acc;

    uint32_t irq_status;
    uint32_t regs[MT7981_AFE_NUM_REGS];
};

#endif
