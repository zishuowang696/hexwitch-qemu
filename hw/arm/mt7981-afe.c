/*
 * MediaTek MT7981/MT7986 AFE (eTDM/I2S) audio controller model
 *
 * This is a register-level subset sufficient for the Linux mt7986-afe
 * driver:
 *   - DL0 memif  (playback ring buffer at AFE_DL0_*)
 *   - VUL0 memif (capture ring buffer at AFE_VUL0_*)
 *   - ETDM OUT5/IN5 enable + format/rate registers
 *   - AFE_IRQ0..2 period elapsed interrupt and status/clear registers
 *
 * The guest memory ring itself is already PCM (decoded by guest software);
 * we read frames from it and hand them to QEMU's audio backend, or fill it
 * from the backend capture voice.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "qemu/log.h"
#include "qemu/module.h"
#include "qemu/error-report.h"
#include "qapi/error.h"
#include "hw/arm/mt7981-afe.h"
#include "system/address-spaces.h"
#include "system/memory.h"

#define AFE_REG(s, off)  ((s)->regs[(off) / 4])

#define R_AUDIO_TOP_CON2       0x0008
#define R_AUDIO_TOP_CON4       0x0010
#define R_AUDIO_ENGEN_CON0     0x0014
#define R_AFE_IRQ_MCU_EN       0x0100
#define R_AFE_IRQ_MCU_STATUS   0x0120
#define R_AFE_IRQ_MCU_CLR      0x0128
#define R_AFE_IRQ0_MCU_CFG0    0x0140
#define R_AFE_IRQ0_MCU_CFG1    0x0144
#define R_AFE_IRQ1_MCU_CFG0    0x0148
#define R_AFE_IRQ1_MCU_CFG1    0x014c
#define R_AFE_IRQ2_MCU_CFG0    0x0150
#define R_AFE_IRQ2_MCU_CFG1    0x0154
#define R_ETDM_IN5_CON0        0x13f0
#define R_ETDM_OUT5_CON0       0x1570
#define R_ETDM_OUT5_CON4       0x1580
#define R_ETDM_OUT5_CON5       0x1584
#define R_AFE_DL0_BASE_MSB     0x3e40
#define R_AFE_DL0_BASE         0x3e44
#define R_AFE_DL0_CUR_MSB      0x3e48
#define R_AFE_DL0_CUR          0x3e4c
#define R_AFE_DL0_END_MSB      0x3e50
#define R_AFE_DL0_END          0x3e54
#define R_AFE_DL0_CON0         0x3e60
#define R_AFE_VUL0_BASE_MSB    0x4220
#define R_AFE_VUL0_BASE        0x4224
#define R_AFE_VUL0_CUR_MSB     0x4228
#define R_AFE_VUL0_CUR         0x422c
#define R_AFE_VUL0_END_MSB     0x4230
#define R_AFE_VUL0_END         0x4234
#define R_AFE_VUL0_CON0        0x4238

#define MEMIF_ON_BIT           BIT(28)
#define ETDM_EN_BIT            BIT(0)

#define DL0_MODE_SHIFT         8
#define DL0_MODE_MASK          0x1f
#define DL0_MONO_BIT           BIT(4)
#define DL0_HD_MODE_MASK       0x3

/* AFE memif_fs rate codes used by the Linux driver (DL0_CON0.MODE). */
static uint32_t afe_rate_from_code(unsigned int code)
{
    static const uint32_t rates[] = {
        [0] = 8000, [1] = 11025, [2] = 12000, [4] = 16000, [5] = 22050,
        [6] = 24000, [8] = 32000, [9] = 44100, [10] = 48000, [13] = 88200,
        [14] = 96000, [17] = 176400, [18] = 192000,
    };

    return code < ARRAY_SIZE(rates) && rates[code] ? rates[code] : 48000;
}

static void afe_update_irq(Mt7981AfeState *s)
{
    uint32_t en = AFE_REG(s, R_AFE_IRQ_MCU_EN) & 0x7;
    bool level = (s->irq_status & en) != 0;

    qemu_set_irq(s->irq, level);
}

static void afe_raise_irq(Mt7981AfeState *s, int idx)
{
    if (idx < 0 || idx >= MT7981_AFE_NUM_IRQS) {
        return;
    }
    s->irq_status |= BIT(idx);
    afe_update_irq(s);
}

static uint32_t afe_irq_period(Mt7981AfeState *s, int idx)
{
    uint32_t period = AFE_REG(s, R_AFE_IRQ0_MCU_CFG1 + idx * 8) & 0xffffff;

    return period ? period : 1024;
}

static int afe_pick_irq(Mt7981AfeState *s, int other)
{
    for (int i = 0; i < MT7981_AFE_NUM_IRQS; i++) {
        if (i == other) {
            continue;
        }
        if (AFE_REG(s, R_AFE_IRQ0_MCU_CFG0 + i * 8) & BIT(0)) {
            return i;
        }
    }
    return other == 0 ? 1 : 0;
}

static uint64_t afe_ring_advance(uint64_t cur, uint64_t n,
                                 uint64_t base, uint64_t end)
{
    uint64_t ring = end - base + 1;

    cur += n;
    if (cur > end) {
        cur = base + (cur - base) % ring;
    }
    return cur;
}

static void afe_clear_irq_range(Mt7981AfeState *s, int idx)
{
    if (idx >= 0 && idx < MT7981_AFE_NUM_IRQS) {
        s->irq_status &= ~BIT(idx);
        afe_update_irq(s);
    }
}

static void afe_out_callback(void *opaque, int free_bytes)
{
    Mt7981AfeState *s = opaque;
    uint8_t buf[4096];
    uint64_t frame_bytes;
    size_t avail;

    if (!s->voice_out || !s->out_active || free_bytes <= 0) {
        return;
    }
    frame_bytes = (uint64_t)s->out_channels * s->out_sample_bytes;
    avail = free_bytes;
    avail -= avail % frame_bytes;

    while (avail > 0) {
        size_t chunk = MIN(avail, sizeof(buf));
        uint64_t until_end = s->out_end - s->out_cur + 1;
        size_t copied;

        chunk -= chunk % frame_bytes;
        if (chunk == 0) {
            break;
        }
        if (chunk > until_end) {
            chunk = until_end;
        }
        if (address_space_read(&address_space_memory, s->out_cur,
                               MEMTXATTRS_UNSPECIFIED, buf, chunk) != MEMTX_OK) {
            break;
        }
        copied = audio_be_write(s->audio_be, s->voice_out, buf, chunk);
        copied -= copied % frame_bytes;
        if (copied == 0) {
            break;
        }
        s->out_cur = afe_ring_advance(s->out_cur, copied,
                                      s->out_base, s->out_end);
        avail -= copied;
        s->out_acc += copied / frame_bytes;
        if (s->out_period && s->out_acc >= s->out_period) {
            s->out_acc %= s->out_period;
            afe_raise_irq(s, s->out_irq);
        }
    }
}

static void afe_in_callback(void *opaque, int avail_bytes)
{
    Mt7981AfeState *s = opaque;
    uint8_t buf[4096];
    uint64_t frame_bytes;
    size_t avail;

    if (!s->voice_in || !s->in_active || avail_bytes <= 0) {
        return;
    }
    frame_bytes = (uint64_t)s->in_channels * s->in_sample_bytes;
    avail = avail_bytes;
    avail -= avail % frame_bytes;

    while (avail > 0) {
        size_t chunk = MIN(avail, sizeof(buf));
        uint64_t until_end = s->in_end - s->in_cur + 1;
        size_t got;

        chunk -= chunk % frame_bytes;
        if (chunk == 0) {
            break;
        }
        if (chunk > until_end) {
            chunk = until_end;
        }
        got = audio_be_read(s->audio_be, s->voice_in, buf, chunk);
        got -= got % frame_bytes;
        if (got == 0) {
            break;
        }
        if (address_space_write(&address_space_memory, s->in_cur,
                                MEMTXATTRS_UNSPECIFIED, buf, got) != MEMTX_OK) {
            break;
        }
        s->in_cur = afe_ring_advance(s->in_cur, got,
                                     s->in_base, s->in_end);
        avail -= got;
        s->in_acc += got / frame_bytes;
        if (s->in_period && s->in_acc >= s->in_period) {
            s->in_acc %= s->in_period;
            afe_raise_irq(s, s->in_irq);
        }
    }
}

static void afe_stop_out(Mt7981AfeState *s)
{
    if (!s->out_active) {
        return;
    }
    s->out_active = false;
    if (s->voice_out) {
        audio_be_set_active_out(s->audio_be, s->voice_out, false);
        audio_be_close_out(s->audio_be, s->voice_out);
        s->voice_out = NULL;
    }
    afe_clear_irq_range(s, s->out_irq);
    s->out_irq = -1;
    s->out_acc = 0;
}

static void afe_stop_in(Mt7981AfeState *s)
{
    if (!s->in_active) {
        return;
    }
    s->in_active = false;
    if (s->voice_in) {
        audio_be_set_active_in(s->audio_be, s->voice_in, false);
        audio_be_close_in(s->audio_be, s->voice_in);
        s->voice_in = NULL;
    }
    afe_clear_irq_range(s, s->in_irq);
    s->in_irq = -1;
    s->in_acc = 0;
}

static bool afe_prepare_backend(Mt7981AfeState *s)
{
    Error *err = NULL;

    if (s->audio_be) {
        return true;
    }
    if (!audio_be_check(&s->audio_be, &err)) {
        error_report_err(err);
        return false;
    }
    return true;
}

static void afe_start_out(Mt7981AfeState *s)
{
    uint32_t con0 = AFE_REG(s, R_AFE_DL0_CON0);
    uint32_t hd = con0 & DL0_HD_MODE_MASK;
    struct audsettings as;

    afe_stop_out(s);
    s->out_base = (uint64_t)AFE_REG(s, R_AFE_DL0_BASE) |
                  ((uint64_t)AFE_REG(s, R_AFE_DL0_BASE_MSB) << 32);
    s->out_end = (uint64_t)AFE_REG(s, R_AFE_DL0_END) |
                 ((uint64_t)AFE_REG(s, R_AFE_DL0_END_MSB) << 32);
    if (s->out_end <= s->out_base) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "mt7981-afe: invalid DL0 buffer %" PRIx64 "..%" PRIx64 "\n",
                      s->out_base, s->out_end);
        return;
    }
    s->out_cur = s->out_base;
    s->out_freq = afe_rate_from_code((con0 >> DL0_MODE_SHIFT) & DL0_MODE_MASK);
    s->out_channels = (con0 & DL0_MONO_BIT) ? 1 : 2;
    s->out_sample_bytes = (hd == 0) ? 2 : 4;
    s->out_acc = 0;
    s->out_irq = afe_pick_irq(s, s->in_active ? s->in_irq : -1);
    s->out_period = afe_irq_period(s, s->out_irq);

    if (!afe_prepare_backend(s)) {
        return;
    }
    as.freq = s->out_freq;
    as.nchannels = s->out_channels;
    as.fmt = (s->out_sample_bytes == 2) ? AUDIO_FORMAT_S16 : AUDIO_FORMAT_S32;
    as.big_endian = false;
    s->voice_out = audio_be_open_out(s->audio_be, NULL, "mt7981-afe.dl1",
                                     s, afe_out_callback, &as);
    if (!s->voice_out) {
        error_report("mt7981-afe: failed to open playback voice");
        return;
    }
    s->out_active = true;
    audio_be_set_active_out(s->audio_be, s->voice_out, true);
    qemu_log_mask(LOG_UNIMP,
                  "mt7981-afe: playback start base=0x%" PRIx64
                  " size=%" PRIu64 " rate=%u ch=%d fmt=%s period=%" PRIu64 "\n",
                  s->out_base, s->out_end - s->out_base + 1, s->out_freq,
                  s->out_channels,
                  s->out_sample_bytes == 2 ? "S16" : "S32", s->out_period);
}

static void afe_start_in(Mt7981AfeState *s)
{
    uint32_t con0 = AFE_REG(s, R_AFE_VUL0_CON0);
    uint32_t hd = con0 & DL0_HD_MODE_MASK;
    struct audsettings as;

    afe_stop_in(s);
    s->in_base = (uint64_t)AFE_REG(s, R_AFE_VUL0_BASE) |
                 ((uint64_t)AFE_REG(s, R_AFE_VUL0_BASE_MSB) << 32);
    s->in_end = (uint64_t)AFE_REG(s, R_AFE_VUL0_END) |
                ((uint64_t)AFE_REG(s, R_AFE_VUL0_END_MSB) << 32);
    if (s->in_end <= s->in_base) {
        qemu_log_mask(LOG_GUEST_ERROR,
                      "mt7981-afe: invalid VUL0 buffer %" PRIx64 "..%" PRIx64 "\n",
                      s->in_base, s->in_end);
        return;
    }
    s->in_cur = s->in_base;
    s->in_freq = afe_rate_from_code((con0 >> DL0_MODE_SHIFT) & DL0_MODE_MASK);
    s->in_channels = (con0 & DL0_MONO_BIT) ? 1 : 2;
    s->in_sample_bytes = (hd == 0) ? 2 : 4;
    s->in_acc = 0;
    s->in_irq = afe_pick_irq(s, s->out_active ? s->out_irq : -1);
    s->in_period = afe_irq_period(s, s->in_irq);

    if (!afe_prepare_backend(s)) {
        return;
    }
    as.freq = s->in_freq;
    as.nchannels = s->in_channels;
    as.fmt = (s->in_sample_bytes == 2) ? AUDIO_FORMAT_S16 : AUDIO_FORMAT_S32;
    as.big_endian = false;
    s->voice_in = audio_be_open_in(s->audio_be, NULL, "mt7981-afe.vul1",
                                   s, afe_in_callback, &as);
    if (!s->voice_in) {
        error_report("mt7981-afe: failed to open capture voice");
        return;
    }
    s->in_active = true;
    audio_be_set_active_in(s->audio_be, s->voice_in, true);
    qemu_log_mask(LOG_UNIMP,
                  "mt7981-afe: capture start base=0x%" PRIx64
                  " size=%" PRIu64 " rate=%u ch=%d fmt=%s period=%" PRIu64 "\n",
                  s->in_base, s->in_end - s->in_base + 1, s->in_freq,
                  s->in_channels,
                  s->in_sample_bytes == 2 ? "S16" : "S32", s->in_period);
}

static bool afe_out_should_run(Mt7981AfeState *s)
{
    return (AFE_REG(s, R_AFE_DL0_CON0) & MEMIF_ON_BIT) &&
           (AFE_REG(s, R_ETDM_OUT5_CON0) & ETDM_EN_BIT);
}

static bool afe_in_should_run(Mt7981AfeState *s)
{
    return (AFE_REG(s, R_AFE_VUL0_CON0) & MEMIF_ON_BIT) &&
           (AFE_REG(s, R_ETDM_IN5_CON0) & ETDM_EN_BIT);
}

static void afe_update_streams(Mt7981AfeState *s)
{
    if (afe_out_should_run(s)) {
        if (!s->out_active) {
            afe_start_out(s);
        }
    } else {
        afe_stop_out(s);
    }

    if (afe_in_should_run(s)) {
        if (!s->in_active) {
            afe_start_in(s);
        }
    } else {
        afe_stop_in(s);
    }
}

static uint64_t afe_mmio_read(void *opaque, hwaddr addr, unsigned size)
{
    Mt7981AfeState *s = opaque;

    if (addr + size > MT7981_AFE_MMIO_SIZE || (addr & 3) || size != 4) {
        return 0;
    }
    switch (addr) {
    case R_AFE_IRQ_MCU_STATUS:
        return s->irq_status;
    case R_AFE_DL0_CUR:
        return s->out_active ? (uint32_t)s->out_cur : AFE_REG(s, addr);
    case R_AFE_DL0_CUR_MSB:
        return s->out_active ? (uint32_t)(s->out_cur >> 32) : AFE_REG(s, addr);
    case R_AFE_VUL0_CUR:
        return s->in_active ? (uint32_t)s->in_cur : AFE_REG(s, addr);
    case R_AFE_VUL0_CUR_MSB:
        return s->in_active ? (uint32_t)(s->in_cur >> 32) : AFE_REG(s, addr);
    default:
        return AFE_REG(s, addr);
    }
}

static void afe_mmio_write(void *opaque, hwaddr addr, uint64_t val,
                           unsigned size)
{
    Mt7981AfeState *s = opaque;

    if (addr + size > MT7981_AFE_MMIO_SIZE || (addr & 3) || size != 4) {
        return;
    }
    val = (uint32_t)val;

    switch (addr) {
    case R_AFE_IRQ_MCU_STATUS:
        return;
    case R_AFE_IRQ_MCU_CLR:
        s->irq_status &= ~(val & 0x7);
        afe_update_irq(s);
        return;
    case R_AFE_DL0_CUR:
    case R_AFE_DL0_CUR_MSB:
    case R_AFE_VUL0_CUR:
    case R_AFE_VUL0_CUR_MSB:
        return;
    default:
        break;
    }

    AFE_REG(s, addr) = val;

    switch (addr) {
    case R_AFE_IRQ_MCU_EN:
        afe_update_irq(s);
        break;
    case R_AFE_DL0_CON0:
    case R_AFE_VUL0_CON0:
    case R_ETDM_OUT5_CON0:
    case R_ETDM_IN5_CON0:
        afe_update_streams(s);
        break;
    default:
        break;
    }
}

static const MemoryRegionOps afe_mmio_ops = {
    .read = afe_mmio_read,
    .write = afe_mmio_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid = {
        .min_access_size = 4,
        .max_access_size = 4,
        .unaligned = false,
    },
    .impl = {
        .min_access_size = 4,
        .max_access_size = 4,
    },
};

static void afe_reset(DeviceState *dev)
{
    Mt7981AfeState *s = MT7981_AFE(dev);

    afe_stop_out(s);
    afe_stop_in(s);
    memset(s->regs, 0, sizeof(s->regs));
    s->irq_status = 0;
    s->out_irq = -1;
    s->in_irq = -1;
    qemu_set_irq(s->irq, false);
}

static void afe_realize(DeviceState *dev, Error **errp)
{
    Mt7981AfeState *s = MT7981_AFE(dev);

    memory_region_init_io(&s->mmio, OBJECT(s), &afe_mmio_ops, s,
                          "mt7981-afe", MT7981_AFE_MMIO_SIZE);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->mmio);
    sysbus_init_irq(SYS_BUS_DEVICE(s), &s->irq);
    s->out_irq = -1;
    s->in_irq = -1;
}

static void afe_class_init(ObjectClass *oc, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(oc);

    dc->realize = afe_realize;
    dc->desc = "MediaTek MT7981/MT7986 AFE (eTDM) audio controller";
    device_class_set_legacy_reset(dc, afe_reset);
}

static const TypeInfo afe_info = {
    .name = TYPE_MT7981_AFE,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(Mt7981AfeState),
    .class_init = afe_class_init,
};

static void afe_register_types(void)
{
    type_register_static(&afe_info);
}

type_init(afe_register_types)
