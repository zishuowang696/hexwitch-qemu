/*
 * NXP i.MX 8M Plus Evaluation Kit System Emulation
 *
 * Copyright (c) 2024, Bernhard Beschow <shentey@gmail.com>
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qemu/units.h"
#include "system/address-spaces.h"
#include "system/blockdev.h"
#include "system/block-backend-io.h"
#include "system/block-backend-global-state.h"
#include "hw/arm/boot.h"
#include "hw/arm/fsl-imx8mp.h"
#include "hw/arm/machines-qom.h"
#include "hw/core/boards.h"
#include "hw/core/loader.h"
#include "hw/core/qdev-properties.h"
#include "system/kvm.h"
#include "system/qtest.h"
#include "qemu/error-report.h"
#include "qapi/error.h"
#include <libfdt.h>

#define TYPE_IMX8MPEVK_MACHINE MACHINE_TYPE_NAME("imx8mp-evk")
#define TYPE_IMX8MP_VENICE_MACHINE MACHINE_TYPE_NAME("imx8mp-venice")
OBJECT_DECLARE_SIMPLE_TYPE(FslImx8mpEvkState, IMX8MPEVK_MACHINE)

#define IMX8MP_BOOT_OFFSET      0x8000
#define IMX8MP_BOOTROM_SIZE     (4 * KiB)
#define IMX8MP_UBOOT_FDT_ADDR   0x43000000
#define IMX8MP_FW_MAX_SIZE      (4 * MiB)
#define IMX8MP_BOOTROM_QUERY_OFFSET    0x100
#define IMX8MP_BOOTROM_DOWNLOAD_OFFSET 0x200
#define IMX8MP_BOOTROM_API_OFFSET      0x980

/* BootROM entry: zero boot args and jump to Gateworks ATF (BL31). */
static const uint8_t imx8mp_bootrom_entry[] = {
    0x00, 0x00, 0x80, 0xd2, 0x01, 0x00, 0x80, 0xd2, 0x02, 0x00, 0x80, 0xd2,
    0x03, 0x00, 0x80, 0xd2, 0xe4, 0x12, 0xa0, 0xd2, 0x80, 0x00, 0x1f, 0xd6,
};

/* Minimal i.MX8M ROM API (0x980): report SD1 boot for U-Boot env init. */
static const uint8_t imx8mp_bootrom_query[] = {
    0x1f, 0x08, 0x00, 0x71, 0xa0, 0x01, 0x00, 0x54, 0x1f, 0x0c, 0x00, 0x71,
    0xe0, 0x01, 0x00, 0x54, 0x1f, 0x04, 0x00, 0x71, 0x20, 0x02, 0x00, 0x54,
    0x1f, 0x10, 0x00, 0x71, 0x60, 0x02, 0x00, 0x54, 0x1f, 0x14, 0x00, 0x71,
    0xa0, 0x02, 0x00, 0x54, 0x1f, 0x18, 0x00, 0x71, 0xe0, 0x02, 0x00, 0x54,
    0x20, 0x1e, 0x80, 0x52, 0xc0, 0x03, 0x5f, 0xd6, 0x23, 0x00, 0xa0, 0x52,
    0x23, 0x00, 0x00, 0xb9, 0x00, 0x1e, 0x80, 0x52, 0xc0, 0x03, 0x5f, 0xd6,
    0x03, 0x40, 0x80, 0x52, 0x23, 0x00, 0x00, 0xb9, 0x00, 0x1e, 0x80, 0x52,
    0xc0, 0x03, 0x5f, 0xd6, 0x03, 0x20, 0x80, 0x52, 0x23, 0x00, 0x00, 0xb9,
    0x00, 0x1e, 0x80, 0x52, 0xc0, 0x03, 0x5f, 0xd6, 0x03, 0x00, 0x90, 0x52,
    0x23, 0x00, 0x00, 0xb9, 0x00, 0x1e, 0x80, 0x52, 0xc0, 0x03, 0x5f, 0xd6,
    0xc3, 0x00, 0x80, 0x52, 0x23, 0x00, 0x00, 0xb9, 0x00, 0x1e, 0x80, 0x52,
    0xc0, 0x03, 0x5f, 0xd6, 0xa3, 0x00, 0xa0, 0x52, 0x03, 0x00, 0x90, 0x72,
    0x23, 0x00, 0x00, 0xb9, 0x00, 0x1e, 0x80, 0x52, 0xc0, 0x03, 0x5f, 0xd6,
};

static const uint8_t imx8mp_bootrom_download[] = {
    0x20, 0x1e, 0x80, 0x52, 0xc0, 0x03, 0x5f, 0xd6,
};

/* struct rom_api at 0x980: ver/tag, reserved, download, query_boot_infor */
static const uint8_t imx8mp_bootrom_api[] = {
    0x01, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x02, 0x00, 0x00,
    0x00, 0x00, 0x00, 0x00, 0x00, 0x01,
};

static void imx8mp_install_bootrom(void)
{
    g_autofree uint8_t *rom = g_malloc0(IMX8MP_BOOTROM_SIZE);

    memcpy(rom, imx8mp_bootrom_entry, sizeof(imx8mp_bootrom_entry));
    memcpy(rom + IMX8MP_BOOTROM_QUERY_OFFSET, imx8mp_bootrom_query,
           sizeof(imx8mp_bootrom_query));
    memcpy(rom + IMX8MP_BOOTROM_DOWNLOAD_OFFSET, imx8mp_bootrom_download,
           sizeof(imx8mp_bootrom_download));
    memcpy(rom + IMX8MP_BOOTROM_API_OFFSET, imx8mp_bootrom_api,
           sizeof(imx8mp_bootrom_api));
    rom_add_blob_fixed("imx8mp.bootrom", rom, IMX8MP_BOOTROM_SIZE, 0);
}


struct FslImx8mpEvkState {
    MachineState parent_obj;

    FslImx8mpState soc;
    CanBusState *canbus[FSL_IMX8MP_NUM_CANS];

    struct arm_boot_info boot_info;
    MemoryRegion bootrom;
    MemoryRegion dram_hole;
};

static void imx8mp_evk_modify_dtb(const struct arm_boot_info *info, void *fdt)
{
    int i, offset;

    /* Temporarily disable following nodes until they are implemented */
    const char *nodes_to_remove[] = {
        "nxp,imx8mp-fspi",
    };

    for (i = 0; i < ARRAY_SIZE(nodes_to_remove); i++) {
        const char *dev_str = nodes_to_remove[i];

        offset = fdt_node_offset_by_compatible(fdt, -1, dev_str);
        while (offset >= 0) {
            fdt_nop_node(fdt, offset);
            offset = fdt_node_offset_by_compatible(fdt, offset, dev_str);
        }
    }

    /* Remove cpu-idle-states property from CPU nodes */
    offset = fdt_node_offset_by_compatible(fdt, -1, "arm,cortex-a53");
    while (offset >= 0) {
        fdt_nop_property(fdt, offset, "cpu-idle-states");
        offset = fdt_node_offset_by_compatible(fdt, offset, "arm,cortex-a53");
    }

    if (kvm_enabled()) {
        /* Use system counter frequency from host CPU to fix time in guest */
        offset = fdt_node_offset_by_compatible(fdt, -1, "arm,armv8-timer");
        while (offset >= 0) {
            fdt_nop_property(fdt, offset, "clock-frequency");
            offset = fdt_node_offset_by_compatible(fdt, offset, "arm,armv8-timer");
        }
    }
}


static uint64_t imx8mp_fdt_prop_u64(const void *p, int len)
{
    if (len == 8) {
        return fdt64_to_cpu(*(const fdt64_t *)p);
    }
    if (len == 4) {
        return fdt32_to_cpu(*(const fdt32_t *)p);
    }
    return 0;
}

static int imx8mp_venice_load_image(const uint8_t *fw, size_t fw_len,
                                    size_t fit_off, const void *fit,
                                    int node, hwaddr fallback_addr,
                                    const char *name,
                                    hwaddr *loaded_addr, uint64_t *loaded_size)
{
    const uint8_t *p;
    int len;
    uint64_t data_pos, data_size, load_addr;
    size_t data_off;

    if (node < 0) {
        return -1;
    }
    p = fdt_getprop(fit, node, "data-position", &len);
    if (!p || len != 4) {
        return -1;
    }
    data_pos = fdt32_to_cpu(*(const fdt32_t *)p);
    p = fdt_getprop(fit, node, "data-size", &len);
    if (!p || len != 4) {
        return -1;
    }
    data_size = fdt32_to_cpu(*(const fdt32_t *)p);
    p = fdt_getprop(fit, node, "load", &len);
    load_addr = p ? imx8mp_fdt_prop_u64(p, len) : fallback_addr;
    data_off = fit_off + data_pos;
    if (data_off > fw_len || data_size > fw_len - data_off) {
        error_report("imx8mp-venice: %s data outside flash image", name);
        return -1;
    }
    rom_add_blob_fixed(name, fw + data_off, data_size, load_addr);
    if (loaded_addr) {
        *loaded_addr = load_addr;
    }
    if (loaded_size) {
        *loaded_size = data_size;
    }
    return 0;
}

static void imx8mp_venice_load_firmware(FslImx8mpEvkState *s)
{
    BlockBackend *blk = NULL;
    const uint8_t *fw;
    uint8_t *buf;
    int64_t img_len;
    size_t read_len, base, off, fit_off = 0;
    const void *fit;
    int images, configs, cfg = -1, sub;
    const char *fdt_name;
    const char *preferred;
    int i;

    for (i = 0; i < FSL_IMX8MP_NUM_USDHCS; i++) {
        DriveInfo *di = drive_get(IF_SD, i, 0);

        if (di) {
            blk = blk_by_legacy_dinfo(di);
            break;
        }
    }
    if (!blk) {
        error_report("imx8mp-venice: SD/eMMC image required "
                     "(-drive file=...,if=sd,bus=2)");
        exit(1);
    }
    img_len = blk_getlength(blk);
    if (img_len <= 0) {
        error_report("imx8mp-venice: failed to get SD/eMMC image size");
        exit(1);
    }
    read_len = MIN((size_t)img_len, IMX8MP_FW_MAX_SIZE);
    buf = g_malloc(read_len);
    if (blk_pread(blk, 0, read_len, buf, 0) < 0) {
        error_report("imx8mp-venice: failed to read SD/eMMC image");
        exit(1);
    }
    fw = buf;

    base = IMX8MP_BOOT_OFFSET;
    if (read_len < base + 64 ||
        ldl_le_p(fw + base) != 0x412000d1) {
        base = 0;
        if (read_len < 64 || ldl_le_p(fw) != 0x412000d1) {
            error_report("imx8mp-venice: i.MX BootROM IVT not found at "
                         "0x%x or 0", IMX8MP_BOOT_OFFSET);
            exit(1);
        }
    }

    for (off = base + 0x40; off + 8 <= read_len; off += 4) {
        if (ldl_be_p(fw + off) != FDT_MAGIC) {
            continue;
        }
        if (fdt_check_header(fw + off) != 0) {
            continue;
        }
        if (fdt_path_offset(fw + off, "/images/atf") >= 0 &&
            fdt_path_offset(fw + off, "/images/uboot") >= 0) {
            fit_off = off;
            break;
        }
    }
    if (!fit_off) {
        error_report("imx8mp-venice: FIT image (ATF+U-Boot) not found");
        exit(1);
    }
    fit = fw + fit_off;
    images = fdt_path_offset(fit, "/images");
    configs = fdt_path_offset(fit, "/configurations");

    preferred = getenv("IMX8MP_BOARD");
    if (!preferred) {
        preferred = "gw72xx";
    }
    if (configs >= 0) {
        for (sub = fdt_first_subnode(fit, configs); sub >= 0;
             sub = fdt_next_subnode(fit, sub)) {
            const char *desc = fdt_getprop(fit, sub, "description", NULL);

            if (desc && strstr(desc, preferred)) {
                cfg = sub;
                break;
            }
            if (cfg < 0) {
                cfg = sub;
            }
        }
    }
    if (cfg >= 0) {
        fdt_name = fdt_getprop(fit, cfg, "fdt", NULL);
    } else {
        fdt_name = "fdt-1";
    }
    if (!fdt_name) {
        fdt_name = "fdt-1";
    }

    {
        hwaddr uboot_addr = 0;
        uint64_t uboot_size = 0;
        hwaddr fdt_addr;

        if (imx8mp_venice_load_image(fw, read_len, fit_off, fit,
                                     fdt_path_offset(fit, "/images/uboot"),
                                     IMX8MP_UBOOT_FDT_ADDR, "imx8mp-uboot",
                                     &uboot_addr, &uboot_size)) {
            exit(1);
        }
        /* SPL appends the control FDT right after U-Boot (U-Boot's _end). */
        fdt_addr = uboot_addr + uboot_size;
        if (imx8mp_venice_load_image(fw, read_len, fit_off, fit,
                                     fdt_subnode_offset_namelen(fit, images,
                                                                fdt_name,
                                                                strlen(fdt_name)),
                                     fdt_addr, "imx8mp-uboot-fdt",
                                     NULL, NULL) ||
            imx8mp_venice_load_image(fw, read_len, fit_off, fit,
                                     fdt_path_offset(fit, "/images/atf"),
                                     0, "imx8mp-atf", NULL, NULL)) {
            exit(1);
        }
    }

    memory_region_init_rom(&s->bootrom, NULL, "imx8mp.bootrom",
                           IMX8MP_BOOTROM_SIZE, &error_fatal);
    memory_region_add_subregion_overlap(get_system_memory(), 0, &s->bootrom, 1);
    imx8mp_install_bootrom();
    g_free(buf);
}

static uint64_t imx8mp_dram_hole_read(void *opaque, hwaddr addr, unsigned size)
{
    return 0;
}

static void imx8mp_dram_hole_write(void *opaque, hwaddr addr, uint64_t val,
                                   unsigned size)
{
}

static const MemoryRegionOps imx8mp_dram_hole_ops = {
    .read = imx8mp_dram_hole_read,
    .write = imx8mp_dram_hole_write,
    .valid.min_access_size = 1,
    .valid.max_access_size = 8,
    .endianness = DEVICE_LITTLE_ENDIAN,
};

static void imx8mp_common_init(MachineState *machine, bool boot_from_flash)
{
    FslImx8mpEvkState *s = (FslImx8mpEvkState *)machine;

    if (machine->ram_size > FSL_IMX8MP_RAM_SIZE_MAX) {
        error_report("RAM size " RAM_ADDR_FMT " above max supported (%08" PRIx64 ")",
                     machine->ram_size, FSL_IMX8MP_RAM_SIZE_MAX);
        exit(1);
    }

    s->boot_info = (struct arm_boot_info) {
        .loader_start = FSL_IMX8MP_RAM_START,
        .board_id = -1,
        .ram_size = machine->ram_size,
        .psci_conduit = QEMU_PSCI_CONDUIT_SMC,
        .modify_dtb = imx8mp_evk_modify_dtb,
    };

    object_initialize_child(OBJECT(machine), "soc", &s->soc, TYPE_FSL_IMX8MP);
    object_property_set_uint(OBJECT(&s->soc), "fec1-phy-num", 1, &error_fatal);
    for (int i = 0; i < FSL_IMX8MP_NUM_CANS; i++) {
        g_autofree char *bus_name = g_strdup_printf("canbus%d", i);

        object_property_set_link(OBJECT(&s->soc), bus_name,
                                 OBJECT(s->canbus[i]), &error_fatal);
    }
    sysbus_realize_and_unref(SYS_BUS_DEVICE(&s->soc), &error_fatal);

    memory_region_add_subregion(get_system_memory(), FSL_IMX8MP_RAM_START,
                                machine->ram);
    if (boot_from_flash && machine->ram_size < 8 * GiB) {
        memory_region_init_io(&s->dram_hole, OBJECT(machine),
                              &imx8mp_dram_hole_ops, NULL,
                              "imx8mp-venice.dram-hole", 8 * GiB - machine->ram_size);
        memory_region_add_subregion(get_system_memory(),
                                    FSL_IMX8MP_RAM_START + machine->ram_size,
                                    &s->dram_hole);
    }

    for (int i = 0; i < FSL_IMX8MP_NUM_USDHCS; i++) {
        BusState *bus;
        DeviceState *carddev;
        BlockBackend *blk;
        DriveInfo *di = drive_get(IF_SD, i, 0);

        if (!di) {
            continue;
        }

        blk = blk_by_legacy_dinfo(di);
        bus = qdev_get_child_bus(DEVICE(&s->soc.usdhc[i]), "sd-bus");
        carddev = qdev_new(TYPE_SD_CARD);
        qdev_prop_set_drive_err(carddev, "drive", blk, &error_fatal);
        qdev_realize_and_unref(carddev, bus, &error_fatal);
    }

    if (!qtest_enabled()) {
        if (boot_from_flash && !machine->kernel_filename) {
            imx8mp_venice_load_firmware(s);
        } else {
            arm_load_kernel(&s->soc.cpu[0], machine, &s->boot_info);
        }
    }
}

static void imx8mp_evk_init(MachineState *machine)
{
    imx8mp_common_init(machine, false);
}

static void imx8mp_venice_init(MachineState *machine)
{
    imx8mp_common_init(machine, true);
}

static const char *imx8mp_evk_get_default_cpu_type(const MachineState *ms)
{
    if (kvm_enabled()) {
        return ARM_CPU_TYPE_NAME("host");
    }

    return ARM_CPU_TYPE_NAME("cortex-a53");
}

static void imx8mp_evk_machine_init(Object *obj)
{
    FslImx8mpEvkState *s = (FslImx8mpEvkState *)obj;

    object_property_add_link(obj, "canbus0", TYPE_CAN_BUS,
                             (Object **)&s->canbus[0],
                             object_property_allow_set_link, 0);

    object_property_add_link(obj, "canbus1", TYPE_CAN_BUS,
                             (Object **)&s->canbus[1],
                             object_property_allow_set_link, 0);
}

static void imx8mp_evk_machine_class_init(ObjectClass *oc, const void *data)
{
    MachineClass *mc = MACHINE_CLASS(oc);

    mc->desc = "NXP i.MX 8M Plus EVK Board";
    mc->init = imx8mp_evk_init;
    mc->default_cpus = 4;
    mc->max_cpus = FSL_IMX8MP_NUM_CPUS;
    mc->default_ram_id = "imx8mp-evk.ram";
    mc->default_ram_size = 6 * GiB;
    mc->get_default_cpu_type = imx8mp_evk_get_default_cpu_type;
}

static void imx8mp_venice_machine_class_init(ObjectClass *oc, const void *data)
{
    MachineClass *mc = MACHINE_CLASS(oc);

    mc->desc = "NXP i.MX 8M Plus industrial board (Gateworks Venice)";
    mc->init = imx8mp_venice_init;
    mc->default_cpus = 4;
    mc->max_cpus = FSL_IMX8MP_NUM_CPUS;
    mc->default_ram_id = "imx8mp-venice.ram";
    mc->default_ram_size = 2 * GiB;
    mc->get_default_cpu_type = imx8mp_evk_get_default_cpu_type;
}

static const TypeInfo imx8mp_evk_machine_types[] = {
    {
        .name = TYPE_IMX8MPEVK_MACHINE,
        .parent = TYPE_MACHINE,
        .class_init = imx8mp_evk_machine_class_init,
        .instance_init = imx8mp_evk_machine_init,
        .instance_size = sizeof(FslImx8mpEvkState),
        .interfaces = aarch64_machine_interfaces,
    },
    {
        .name = TYPE_IMX8MP_VENICE_MACHINE,
        .parent = TYPE_MACHINE,
        .class_init = imx8mp_venice_machine_class_init,
        .instance_init = imx8mp_evk_machine_init,
        .instance_size = sizeof(FslImx8mpEvkState),
        .interfaces = aarch64_machine_interfaces,
    },
};

DEFINE_TYPES(imx8mp_evk_machine_types)
