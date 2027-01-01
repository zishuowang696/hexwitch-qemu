/*
 * MediaTek MT7981/MT7986/MT7988 SoC integration registers
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "qemu/units.h"
#include "qemu/bswap.h"
#include "qemu/log.h"
#include "qemu/error-report.h"
#include "hw/core/qdev-properties.h"
#include "target/arm/arm-powerctl.h"
#include "hw/arm/mt7981-soc.h"

static uint64_t soc_pad_lookup(Mt7981SocState *s, hwaddr addr)
{
    hwaddr abs_addr = (hwaddr)0x10000000 + addr;
    gpointer v;

    if (abs_addr >= 0x10240000 && abs_addr < 0x10250000) {
        addr -= 0x10000; /* mirror DRAMC CHB onto CHA */
        abs_addr -= 0x10000;
    }
    if (abs_addr == 0x1001b320) {
        uint32_t cfg = (uint32_t)(uintptr_t)g_hash_table_lookup(
            s->regs, (gpointer)(uintptr_t)(0x1001b324 - 0x10000000));
        uint32_t valid = cfg & 0xffff;
        return valid ? (((uint64_t)valid << 16) | 0x1000) : 0;
    }
    if (abs_addr == 0x10234050 || abs_addr == 0x102340c8) {
        return 1;
    }
    if (abs_addr == 0x10234120) {
        return 0x13; /* engine2 done + compare pass */
    }
    if (abs_addr == 0x10234124) {
        return 0xff; /* engine2 data-lane compare pass mask */
    }
    if (abs_addr == 0x10234080) {
        return 4; /* RWOFOEN queue complete */
    }
    if (abs_addr == 0x10234170) {
        return 8;
    }
    if (abs_addr == 0x10238500) {
        return 0x2323; /* DQS gating window status */
    }
    if (abs_addr == 0x1020f004) {
        return 0x10; /* TRNG DRBG valid */
    }
    if (abs_addr >= 0x11d10028 && abs_addr <= 0x11d10034) {
        return 0x40000000; /* topmisc CPU power handshake ready */
    }
    if (abs_addr == 0x1032fffc) {
        return 0x35ca; /* EIP97 HIA version */
    }
    if (abs_addr == 0x1033fffc) {
        return 0x9e61; /* EIP97 version */
    }
    if (abs_addr == 0x10331ffc) {
        return 0x31ce; /* EIP206 PE version */
    }
    if (abs_addr == 0x103313fc) {
        return 0x9f60; /* EIP96 packet engine version */
    }
    if (abs_addr == 0x1032fff8) {
        return 0x04000001; /* EIP97 HIA options: hwdataw=2, 1 ring */
    }
    if (abs_addr == 0x1032e01c) {
        return 0x36c9; /* EIP201 ring AIC version */
    }
    if (abs_addr == 0x1032f604) {
        return 0xf000; /* DSE thread complete */
    }
    if (abs_addr >= 0x11f208dc && abs_addr < 0x11f208ec) {
        return 0x01010101; /* MT7981 PHY efuse calibration words */
    }
    if (abs_addr == 0x11f208c8) {
        return 0x3cf0; /* USB3 RX/TX impedance calibration */
    }
    if (abs_addr == 0x11f208c9) {
        return 0x3c; /* USB3 interrupt threshold calibration */
    }
    if (abs_addr >= 0x11f20274 && abs_addr < 0x11f20280) {
        return 0x01010101; /* MT7981 thermal calibration words */
    }
    if (s->is_mt7988) {
        if (abs_addr == 0x1001f200) {
            return 0x4000; /* BPI-R4 reset button GPIO14 released */
        }
        if (abs_addr == 0x1001f6f0) {
            return 2u << 10; /* boot media: eMMC */
        }
    }
    /*
     * MT7981 pinctrl DIN (GPIO input) banks: GPIO0..63. No button is
     * wired to be pressed: OpenWrt One's user/reset keys are
     * GPIO_ACTIVE_LOW (GPIO 0 / GPIO 1), so an all-ones input register
     * means "released" and U-Boot's check_buttons falls through to
     * boot_production instead of boot_recovery.
     */
    if (abs_addr == 0x11d00200 || abs_addr == 0x11d00210) {
        return 0xffffffffu;
    }
    if (abs_addr == 0x1020f030) {
        uint32_t x = s->trng_state ? s->trng_state : 0x12345678;
        x ^= x << 13;
        x ^= x >> 17;
        x ^= x << 5;
        s->trng_state = x;
        return x;
    }
    v = g_hash_table_lookup(s->regs, (gpointer)(uintptr_t)addr);
    return v ? (uint64_t)(uintptr_t)v : 0;
}

static void soc_pad_store(Mt7981SocState *s, hwaddr addr, uint32_t val)
{
    hwaddr abs_addr = (hwaddr)0x10000000 + addr;

    if (abs_addr == 0x1001b320) {
        return;
    }
    if (abs_addr == 0x10400040 || abs_addr == 0x100e2298) {
        s->cpu_entry[1] = val;
    } else if (abs_addr == 0x10400048 || abs_addr == 0x100e22c0) {
        s->cpu_entry[2] = val;
    } else if (abs_addr == 0x10400050 || abs_addr == 0x100e22c8) {
        s->cpu_entry[3] = val;
    }
    if (abs_addr >= 0x11d1002c && abs_addr <= 0x11d10034 && (val & 2)) {
        unsigned cpu = (abs_addr - 0x11d10028) >> 2;

        if (cpu < 4 && s->cpu_entry[cpu] && !s->cpu_started[cpu] &&
            s->cpu_mpidr[cpu]) {
            s->cpu_started[cpu] = true;
            arm_set_cpu_on(s->cpu_mpidr[cpu], s->cpu_entry[cpu], 0, 3, true);
        }
    }
    if (abs_addr >= 0x10240000 && abs_addr < 0x10250000) {
        addr -= 0x10000;
        abs_addr -= 0x10000;
    }
    g_hash_table_insert(s->regs, (gpointer)(uintptr_t)addr,
                        (gpointer)(uintptr_t)val);
}

static uint64_t soc_pad_read(void *opaque, hwaddr addr, unsigned size)
{
    Mt7981SocState *s = opaque;
    uint64_t ret;

    if (size == 8) {
        ret = soc_pad_lookup(s, addr) | (soc_pad_lookup(s, addr + 4) << 32);
    } else {
        ret = soc_pad_lookup(s, addr);
        ret &= (1ULL << (size * 8)) - 1;
    }
    qemu_log_mask(LOG_UNIMP, "openwrt-one: unmodeled read 0x%08" PRIx64 " = 0x%" PRIx64 " size %u\n",
                  (hwaddr)0x10000000 + addr, ret, size);
    return ret;
}

static void soc_pad_write(void *opaque, hwaddr addr, uint64_t val, unsigned size)
{
    Mt7981SocState *s = opaque;

    if (size == 8) {
        soc_pad_store(s, addr, (uint32_t)val);
        soc_pad_store(s, addr + 4, (uint32_t)(val >> 32));
    } else {
        soc_pad_store(s, addr, (uint32_t)val);
    }
    if (addr >= 0x6000 && addr < 0x8000)
        error_report("toprgu_dbg: addr=0x%08llx val=0x%llx size=%u", (unsigned long long)addr, (unsigned long long)val, size);
    {
        static uint64_t seen_cnt;
        static uint32_t last_addr[32];
        static int last_n;
        int found = 0;
        for (int k = 0; k < last_n; k++) if (last_addr[k] == (uint32_t)addr) { found = 1; break; }
        if (!found && last_n < 32) {
            last_addr[last_n++] = (uint32_t)addr;
            error_report("soc_dbg_all: new write addr=0x%08llx val=0x%llx size=%u cnt=%llu",
                         (unsigned long long)addr, (unsigned long long)val, size, (unsigned long long)++seen_cnt);
        }
    }
    qemu_log_mask(LOG_UNIMP, "openwrt-one: unmodeled write 0x%08" PRIx64 " = 0x%" PRIx64 " size %u\n",
                  (hwaddr)0x10000000 + addr, val, size);
}

static const MemoryRegionOps soc_pad_ops = {
    .read = soc_pad_read,
    .write = soc_pad_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 8,
    .impl.min_access_size = 1,
    .impl.max_access_size = 8,
};


static uint64_t mt7981_chipid_read(void *opaque, hwaddr addr, unsigned size)
{
    Mt7981SocState *s = opaque;

    return addr == 0 ? s->chip_id : 0;
}

static void mt7981_chipid_write(void *opaque, hwaddr addr, uint64_t val,
                                unsigned size)
{
}

static const MemoryRegionOps mt7981_chipid_ops = {
    .read = mt7981_chipid_read,
    .write = mt7981_chipid_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 4,
};

void mt7981_soc_set_cpu_mpidr(Mt7981SocState *s, unsigned int cpu,
                              uint64_t mpidr)
{
    if (cpu < ARRAY_SIZE(s->cpu_mpidr)) {
        s->cpu_mpidr[cpu] = mpidr;
    }
}

static void mt7981_soc_realize(DeviceState *dev, Error **errp)
{
    Mt7981SocState *s = MT7981_SOC(dev);

    s->regs = g_hash_table_new(g_direct_hash, g_direct_equal);
    memory_region_init_io(&s->pad_mmio, OBJECT(s), &soc_pad_ops, s,
                          "mt7981-soc.pad", 0x10000000);
    memory_region_init_io(&s->chipid_mmio, OBJECT(s), &mt7981_chipid_ops, s,
                          "mt7981-soc.chipid", 0x1000);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->pad_mmio);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->chipid_mmio);
}

static const Property mt7981_soc_props[] = {
    DEFINE_PROP_BOOL("mt7988", Mt7981SocState, is_mt7988, false),
    DEFINE_PROP_UINT32("chip-id", Mt7981SocState, chip_id, 0x7981),
};

static void mt7981_soc_class_init(ObjectClass *oc, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(oc);

    dc->realize = mt7981_soc_realize;
    dc->desc = "MediaTek MT7981/MT7986/MT7988 SoC integration registers";
    device_class_set_props(dc, mt7981_soc_props);
}

static const TypeInfo mt7981_soc_info = {
    .name = TYPE_MT7981_SOC,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(Mt7981SocState),
    .class_init = mt7981_soc_class_init,
};

static void mt7981_soc_register_types(void)
{
    type_register_static(&mt7981_soc_info);
}

type_init(mt7981_soc_register_types)
