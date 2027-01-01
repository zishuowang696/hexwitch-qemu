/*
 * Minimal Raspberry Pi 5 SD-image boot loader for QEMU raspi5
 *
 * Emulates the key job of the RPi5 SPI EEPROM bootloader: locate the FAT
 * boot partition on the SD card, read config.txt/cmdline.txt, load the
 * kernel and optional initramfs, and hand them to QEMU's ARM loader.
 * The real EEPROM firmware runs on VideoCore and is not executed here.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "qemu/osdep.h"
#include "qemu/error-report.h"
#include "qemu/units.h"
#include "hw/arm/raspi5-boot.h"
#include "system/block-backend-io.h"

#include <unistd.h>

#include "raspi5-dtb.inc"


/* Optional DTB loaded from the SD card (config.txt device_tree=...). */
static uint8_t *r5_sd_dtb_data;
static size_t r5_sd_dtb_len;
static char *r5_sd_dtb_name;

/* Parsed config.txt settings that only affect observable behaviour. */
typedef struct R5ConfigInfo {
    char *device_tree;   /* device_tree=... */
    GPtrArray *overlays; /* dtoverlay=... (name[,key=val]...) */
    GPtrArray *params;   /* dtparam=... */
} R5ConfigInfo;

typedef struct R5Fat {
    BlockBackend *blk;
    uint64_t base;
    uint32_t sectors_per_cluster;
    uint32_t reserved_sectors;
    uint32_t num_fats;
    uint32_t root_entry_count;
    uint32_t total_sectors;
    uint32_t fat_size;
    uint32_t root_dir_sectors;
    uint32_t first_data_sector;
    uint32_t root_cluster;
    int fat_type;
} R5Fat;

typedef struct R5DirEntry {
    uint32_t cluster;
    uint32_t size;
    uint8_t attr;
} R5DirEntry;

static uint16_t r5_le16(const uint8_t *p)
{
    return p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t r5_le32(const uint8_t *p)
{
    return p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) |
           ((uint32_t)p[3] << 24);
}

static bool r5_read_at(BlockBackend *blk, uint64_t offset, void *buf, size_t len)
{
    return blk_pread(blk, offset, len, buf, 0) >= 0;
}

static bool r5_is_fat_vbr(const uint8_t *s)
{
    uint16_t bps = r5_le16(s + 11);
    uint8_t spc = s[13];
    uint16_t reserved = r5_le16(s + 14);
    uint8_t nfats = s[16];
    uint32_t fatsz = r5_le16(s + 22) ? r5_le16(s + 22) : r5_le32(s + 36);

    return s[510] == 0x55 && s[511] == 0xaa &&
           bps == 512 && spc != 0 && (spc & (spc - 1)) == 0 &&
           reserved != 0 && nfats != 0 && fatsz != 0;
}

static bool r5_fat_init(R5Fat *fs, BlockBackend *blk)
{
    uint8_t sec[512];
    uint64_t base = 0;
    bool found = false;

    memset(fs, 0, sizeof(*fs));
    fs->blk = blk;
    if (!r5_read_at(blk, 0, sec, sizeof(sec))) {
        return false;
    }
    if (r5_is_fat_vbr(sec)) {
        found = true;
    } else {
        for (int i = 0; i < 4; i++) {
            const uint8_t *e = sec + 446 + i * 16;
            uint8_t type = e[4];
            uint32_t lba = r5_le32(e + 8);

            if (!lba ||
                (type != 0x01 && type != 0x04 && type != 0x06 &&
                 type != 0x0b && type != 0x0c && type != 0x0e)) {
                continue;
            }
            base = (uint64_t)lba * 512;
            if (r5_read_at(blk, base, sec, sizeof(sec)) &&
                r5_is_fat_vbr(sec)) {
                found = true;
                break;
            }
        }
    }
    if (!found) {
        return false;
    }

    fs->base = base;
    fs->sectors_per_cluster = sec[13];
    fs->reserved_sectors = r5_le16(sec + 14);
    fs->num_fats = sec[16];
    fs->root_entry_count = r5_le16(sec + 17);
    fs->total_sectors = r5_le16(sec + 19) ? r5_le16(sec + 19) :
                                               r5_le32(sec + 32);
    fs->fat_size = r5_le16(sec + 22) ? r5_le16(sec + 22) :
                                       r5_le32(sec + 36);
    fs->root_dir_sectors =
        (fs->root_entry_count * 32 + 511) / 512;
    fs->first_data_sector = fs->reserved_sectors +
                            fs->num_fats * fs->fat_size +
                            fs->root_dir_sectors;
    if (fs->first_data_sector >= fs->total_sectors) {
        return false;
    }

    {
        uint32_t data_sectors = fs->total_sectors - fs->first_data_sector;
        uint32_t clusters = data_sectors / fs->sectors_per_cluster;

        if (clusters < 4085) {
            fs->fat_type = 12;
        } else if (clusters < 65525) {
            fs->fat_type = 16;
        } else {
            fs->fat_type = 32;
        }
    }
    fs->root_cluster = fs->fat_type == 32 ? r5_le32(sec + 44) : 0;
    return true;
}

static uint32_t r5_fat_next(R5Fat *fs, uint32_t cluster)
{
    uint64_t fat_base = fs->base +
                        (uint64_t)fs->reserved_sectors * 512;
    uint8_t b[4];
    uint32_t val;

    if (fs->fat_type == 12) {
        uint64_t off = cluster + (cluster >> 1);
        if (!r5_read_at(fs->blk, fat_base + off, b, 2)) {
            return 0xffffffff;
        }
        val = r5_le16(b);
        if (cluster & 1) {
            val >>= 4;
        }
        val &= 0xfff;
        return val >= 0xff8 ? 0xffffffff : val;
    } else if (fs->fat_type == 16) {
        uint64_t off = (uint64_t)cluster * 2;
        if (!r5_read_at(fs->blk, fat_base + off, b, 2)) {
            return 0xffffffff;
        }
        val = r5_le16(b);
        return val >= 0xfff8 ? 0xffffffff : val;
    } else {
        uint64_t off = (uint64_t)cluster * 4;
        if (!r5_read_at(fs->blk, fat_base + off, b, 4)) {
            return 0xffffffff;
        }
        val = r5_le32(b) & 0x0fffffff;
        return val >= 0x0ffffff8 ? 0xffffffff : val;
    }
}

static bool r5_fat_read_dir(R5Fat *fs, uint32_t dir_cluster,
                            bool fixed_root, GByteArray **out)
{
    GByteArray *dir = g_byte_array_new();

    if (fixed_root) {
        uint64_t root_start = fs->base +
            (uint64_t)(fs->reserved_sectors +
                       fs->num_fats * fs->fat_size) * 512;
        size_t len = (size_t)fs->root_dir_sectors * 512;
        uint8_t *buf = g_malloc(len);

        if (!r5_read_at(fs->blk, root_start, buf, len)) {
            g_free(buf);
            g_byte_array_free(dir, TRUE);
            return false;
        }
        g_byte_array_append(dir, buf, len);
        g_free(buf);
    } else {
        uint32_t cluster = dir_cluster;
        uint32_t cluster_bytes = fs->sectors_per_cluster * 512;
        uint32_t guard = 0;
        uint8_t *buf = g_malloc(cluster_bytes);

        if (cluster < 2) {
            g_free(buf);
            g_byte_array_free(dir, TRUE);
            return false;
        }
        while (cluster >= 2 && cluster < 0x0ffffff0 && guard++ < 65536) {
            uint64_t off = fs->base +
                ((uint64_t)fs->first_data_sector +
                 (uint64_t)(cluster - 2) * fs->sectors_per_cluster) * 512;

            if (!r5_read_at(fs->blk, off, buf, cluster_bytes)) {
                g_free(buf);
                g_byte_array_free(dir, TRUE);
                return false;
            }
            g_byte_array_append(dir, buf, cluster_bytes);
            cluster = r5_fat_next(fs, cluster);
            if (cluster == 0xffffffff) {
                break;
            }
        }
        g_free(buf);
    }
    *out = dir;
    return true;
}

static void r5_short_name(const uint8_t *e, char *out, size_t out_len)
{
    char base[9], ext[4];
    int blen = 8, elen = 3;
    size_t pos = 0;

    memcpy(base, e, 8);
    memcpy(ext, e + 8, 3);
    while (blen > 0 && base[blen - 1] == ' ') {
        blen--;
    }
    while (elen > 0 && ext[elen - 1] == ' ') {
        elen--;
    }
    if (blen > 0 && (uint8_t)base[0] == 0x05) {
        base[0] = (char)0xe5;
    }
    for (int i = 0; i < blen && pos + 1 < out_len; i++) {
        out[pos++] = base[i];
    }
    if (elen > 0 && pos + 1 < out_len) {
        out[pos++] = '.';
        for (int i = 0; i < elen && pos + 1 < out_len; i++) {
            out[pos++] = ext[i];
        }
    }
    out[pos] = 0;
}

static void r5_lfn_store(uint16_t *lfn, int *lfn_max, const uint8_t *e)
{
    static const int pos[13] = {
        1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30
    };
    uint8_t seq = e[0] & 0x1f;

    if (seq == 0 || seq > 20) {
        return;
    }
    if (seq > *lfn_max) {
        *lfn_max = seq;
    }
    for (int i = 0; i < 13; i++) {
        lfn[(seq - 1) * 13 + i] = r5_le16(e + pos[i]);
    }
}

static bool r5_fat_dir_find(R5Fat *fs, uint32_t dir_cluster,
                            bool fixed_root, const char *name,
                            R5DirEntry *out)
{
    GByteArray *dir = NULL;
    uint16_t lfn[260];
    int lfn_max = 0;
    bool lfn_active = false;
    bool found = false;

    memset(lfn, 0, sizeof(lfn));
    if (!r5_fat_read_dir(fs, dir_cluster, fixed_root, &dir)) {
        return false;
    }

    for (size_t off = 0; off + 32 <= dir->len && !found; off += 32) {
        const uint8_t *e = dir->data + off;
        uint8_t attr = e[11];

        if (e[0] == 0x00) {
            break;
        }
        if (e[0] == 0xe5) {
            lfn_active = false;
            lfn_max = 0;
            continue;
        }
        if ((attr & 0x3f) == 0x0f) {
            if (!lfn_active) {
                memset(lfn, 0, sizeof(lfn));
                lfn_max = 0;
                lfn_active = true;
            }
            r5_lfn_store(lfn, &lfn_max, e);
            continue;
        }
        if (attr & 0x08) {
            lfn_active = false;
            lfn_max = 0;
            continue;
        }

        {
            char sname[16];
            char lname[261];
            size_t li = 0;

            r5_short_name(e, sname, sizeof(sname));
            lname[0] = 0;
            if (lfn_active) {
                for (int i = 0; i < lfn_max * 13 && li + 1 < sizeof(lname);
                     i++) {
                    uint16_t c = lfn[i];
                    if (c == 0) {
                        break;
                    }
                    lname[li++] = (c >= 32 && c < 128) ? (char)c : '?';
                }
                lname[li] = 0;
            }
            if ((li && g_ascii_strcasecmp(lname, name) == 0) ||
                g_ascii_strcasecmp(sname, name) == 0) {
                out->cluster = r5_le16(e + 26);
                if (fs->fat_type == 32) {
                    out->cluster |= (uint32_t)r5_le16(e + 20) << 16;
                }
                out->size = r5_le32(e + 28);
                out->attr = attr;
                found = true;
            }
        }
        lfn_active = false;
        lfn_max = 0;
    }
    g_byte_array_free(dir, TRUE);
    return found;
}

static bool r5_fat_lookup(R5Fat *fs, const char *path,
                          R5DirEntry *out, bool *is_dir)
{
    g_auto(GStrv) parts = g_strsplit(path, "/", -1);
    uint32_t dir_cluster = fs->fat_type == 32 ? fs->root_cluster : 0;
    bool fixed_root = fs->fat_type != 32;

    for (int i = 0; parts[i]; i++) {
        R5DirEntry ent;
        bool last = true;

        if (!parts[i][0]) {
            continue;
        }
        for (int j = i + 1; parts[j]; j++) {
            if (parts[j][0]) {
                last = false;
                break;
            }
        }
        if (!r5_fat_dir_find(fs, dir_cluster, fixed_root, parts[i], &ent)) {
            return false;
        }
        if (last) {
            if (out) {
                *out = ent;
            }
            if (is_dir) {
                *is_dir = (ent.attr & 0x10) != 0;
            }
            return true;
        }
        if (!(ent.attr & 0x10) || ent.cluster < 2) {
            return false;
        }
        dir_cluster = ent.cluster;
        fixed_root = false;
    }
    return false;
}

static bool r5_fat_read_file(R5Fat *fs, const char *path,
                             uint8_t **buf_out, size_t *len_out)
{
    R5DirEntry ent;
    bool is_dir = false;
    uint8_t *buf;
    uint32_t cluster_bytes;
    uint8_t *cluster_buf;
    size_t off = 0;
    uint32_t cluster;
    uint32_t guard = 0;

    if (!r5_fat_lookup(fs, path, &ent, &is_dir) || is_dir) {
        return false;
    }
    if (ent.size > 512 * MiB) {
        return false;
    }
    buf = g_malloc(ent.size ? ent.size : 1);
    if (ent.size == 0) {
        *buf_out = buf;
        *len_out = 0;
        return true;
    }

    cluster_bytes = fs->sectors_per_cluster * 512;
    cluster_buf = g_malloc(cluster_bytes);
    cluster = ent.cluster;
    while (off < ent.size) {
        uint64_t byte_off;
        size_t n;

        if (cluster < 2 || guard++ > 0x100000) {
            g_free(cluster_buf);
            g_free(buf);
            return false;
        }
        byte_off = fs->base +
            ((uint64_t)fs->first_data_sector +
             (uint64_t)(cluster - 2) * fs->sectors_per_cluster) * 512;
        if (!r5_read_at(fs->blk, byte_off, cluster_buf, cluster_bytes)) {
            g_free(cluster_buf);
            g_free(buf);
            return false;
        }
        n = MIN((size_t)cluster_bytes, (size_t)ent.size - off);
        memcpy(buf + off, cluster_buf, n);
        off += n;
        if (off < ent.size) {
            cluster = r5_fat_next(fs, cluster);
            if (cluster == 0xffffffff) {
                g_free(cluster_buf);
                g_free(buf);
                return false;
            }
        }
    }
    g_free(cluster_buf);
    *buf_out = buf;
    *len_out = ent.size;
    return true;
}

static char *r5_trim(char *s)
{
    char *end;

    while (g_ascii_isspace(*s)) {
        s++;
    }
    end = s + strlen(s);
    while (end > s && g_ascii_isspace(end[-1])) {
        *--end = 0;
    }
    return s;
}

static char *r5_read_text(R5Fat *fs, const char *path)
{
    uint8_t *raw;
    size_t len;
    char *text;

    if (!r5_fat_read_file(fs, path, &raw, &len) || len > 64 * KiB) {
        return NULL;
    }
    text = g_malloc(len + 1);
    memcpy(text, raw, len);
    text[len] = 0;
    g_free(raw);
    return text;
}

static void r5_parse_config(R5Fat *fs, char **kernel, char **initrd,
                            char **cmdline, R5ConfigInfo *info)
{
    char *text = r5_read_text(fs, "config.txt");
    char **lines;

    if (!text) {
        return;
    }
    lines = g_strsplit(text, "\n", -1);
    for (int i = 0; lines[i]; i++) {
        char *line = lines[i];
        char *hash = strchr(line, '#');
        char *val;

        if (hash) {
            *hash = 0;
        }
        line = r5_trim(line);
        if (!*line || *line == '[') {
            continue;
        }
        if (g_str_has_prefix(line, "kernel=")) {
            val = r5_trim(line + strlen("kernel="));
            if (*val) {
                g_free(*kernel);
                *kernel = g_strdup(val);
            }
        } else if (g_str_has_prefix(line, "initramfs") &&
                   (line[9] == 0 || g_ascii_isspace(line[9]))) {
            val = line + 9;
            while (*val && g_ascii_isspace(*val)) {
                val++;
            }
            {
                char *end = val;
                while (*end && !g_ascii_isspace(*end)) {
                    end++;
                }
                if (end > val) {
                    g_free(*initrd);
                    *initrd = g_strndup(val, end - val);
                }
            }
        } else if (g_str_has_prefix(line, "cmdline=")) {
            val = r5_trim(line + strlen("cmdline="));
            if (*val) {
                g_free(*cmdline);
                *cmdline = g_strdup(val);
            }
        } else if (g_str_has_prefix(line, "device_tree=")) {
            val = r5_trim(line + strlen("device_tree="));
            if (*val) {
                if (info) {
                    g_free(info->device_tree);
                    info->device_tree = g_strdup(val);
                }
                g_clear_pointer(&r5_sd_dtb_name, g_free);
                r5_sd_dtb_name = g_strdup(val);
            }
        } else if (g_str_has_prefix(line, "dtoverlay=")) {
            val = r5_trim(line + strlen("dtoverlay="));
            if (*val) {
                if (info && info->overlays) {
                    g_ptr_array_add(info->overlays, g_strdup(val));
                }
                /* The virtual platform has a fixed built-in DTB; record the
                 * request so the user knows it was seen. */
                error_report("raspi5: config.txt dtoverlay=%s ignored "
                             "(using built-in virtual DTB)", val);
            }
        } else if (g_str_has_prefix(line, "dtparam=")) {
            val = r5_trim(line + strlen("dtparam="));
            if (*val) {
                if (info && info->params) {
                    g_ptr_array_add(info->params, g_strdup(val));
                }
            }
        }
    }
    g_strfreev(lines);
    g_free(text);
}

static bool r5_file_exists(R5Fat *fs, const char *path)
{
    R5DirEntry ent;
    bool is_dir = false;

    return r5_fat_lookup(fs, path, &ent, &is_dir) && !is_dir;
}

static char *r5_pick_file(R5Fat *fs, const char *preferred,
                          const char *const *candidates, size_t count)
{
    if (preferred && *preferred) {
        char *p = g_strdup(preferred);

        if (p[0] == '/') {
            memmove(p, p + 1, strlen(p));
        }
        if (r5_file_exists(fs, p)) {
            return p;
        }
        if (!g_str_has_prefix(p, "boot/")) {
            char *alt = g_strdup_printf("boot/%s", p);
            if (r5_file_exists(fs, alt)) {
                g_free(p);
                return alt;
            }
            g_free(alt);
        }
        g_free(p);
    }
    for (size_t i = 0; i < count; i++) {
        if (r5_file_exists(fs, candidates[i])) {
            return g_strdup(candidates[i]);
        }
    }
    return NULL;
}

static char *r5_write_temp(const char *tag, const uint8_t *data, size_t len)
{
    char *tmpl = g_strdup_printf("raspi5-%s-XXXXXX", tag);
    char *path = NULL;
    GError *err = NULL;
    int fd = g_file_open_tmp(tmpl, &path, &err);
    size_t off = 0;

    g_free(tmpl);
    if (fd < 0) {
        error_report("raspi5: failed to create %s temp file: %s",
                     tag, err ? err->message : "unknown error");
        g_clear_error(&err);
        return NULL;
    }
    g_clear_error(&err);
    while (off < len) {
        ssize_t n = write(fd, data + off, len - off);
        if (n < 0 && errno == EINTR) {
            continue;
        }
        if (n <= 0) {
            close(fd);
            unlink(path);
            g_free(path);
            return NULL;
        }
        off += n;
    }
    close(fd);
    return path;
}

static char *r5_prepare_cmdline(const char *cmdline)
{
    g_auto(GStrv) words = g_strsplit_set(cmdline ? cmdline : "", " \t", -1);
    GString *s = g_string_new("");

    for (int i = 0; words[i]; i++) {
        if (!words[i][0] || g_str_has_prefix(words[i], "console=") ||
            strcmp(words[i], "quiet") == 0) {
            continue;
        }
        if (s->len) {
            g_string_append_c(s, ' ');
        }
        g_string_append(s, words[i]);
    }
    if (s->len) {
        g_string_append_c(s, ' ');
    }
    g_string_append(s, "console=ttyAMA0,115200 earlycon=pl011,0x7d001000");
    return g_string_free(s, false);
}

bool raspi5_boot_from_sd(MachineState *ms, BlockBackend *blk)
{
    static const char *const kernel_candidates[] = {
        "kernel_2712.img", "kernel8.img", "kernel.img", "vmlinuz",
        "Image", "boot/kernel_2712.img", "boot/kernel8.img",
        "boot/kernel.img", "boot/vmlinuz", "boot/vmlinuz-rpi",
    };
    static const char *const initrd_candidates[] = {
        "initramfs_2712", "initramfs8", "initramfs-rpi", "initrd.img",
        "initrd", "boot/initramfs_2712", "boot/initramfs-rpi",
        "boot/initrd.img",
    };
    R5Fat fs;
    R5ConfigInfo cfg = { 0 };
    char *cfg_kernel = NULL;
    char *cfg_initrd = NULL;
    char *cfg_cmdline = NULL;
    char *kernel_file = NULL;
    char *initrd_file = NULL;
    char *cmdline = NULL;
    uint8_t *kernel_data = NULL;
    uint8_t *initrd_data = NULL;
    size_t kernel_len = 0;
    size_t initrd_len = 0;
    char *kernel_tmp;
    char *initrd_tmp = NULL;

    if (!r5_fat_init(&fs, blk)) {
        error_report("raspi5: no FAT boot partition found on SD image");
        return false;
    }
    r5_parse_config(&fs, &cfg_kernel, &cfg_initrd, &cfg_cmdline, &cfg);

    /* config.txt device_tree=...: load a replacement DTB from the SD card. */
    if (cfg.device_tree) {
        char *dtb_name = g_strdup(cfg.device_tree);
        uint8_t *dtb_raw = NULL;
        size_t dtb_len = 0;
        const char *cands[2] = { dtb_name, NULL };
        char *dtb_file = r5_pick_file(&fs, NULL, cands, 1);

        if (dtb_file && r5_fat_read_file(&fs, dtb_file, &dtb_raw, &dtb_len) &&
            dtb_len > 8 && r5_le32(dtb_raw) == 0xd00dfeed) {
            g_free(r5_sd_dtb_data);
            r5_sd_dtb_data = dtb_raw;
            r5_sd_dtb_len = dtb_len;
            error_report("raspi5: device_tree=%s loaded from SD (%zu bytes)",
                         cfg.device_tree, dtb_len);
        } else {
            error_report("raspi5: device_tree=%s not found or invalid; "
                         "using built-in DTB", cfg.device_tree);
            g_free(dtb_raw);
        }
        g_free(dtb_file);
        g_free(dtb_name);
    }

    kernel_file = r5_pick_file(&fs, cfg_kernel, kernel_candidates,
                               ARRAY_SIZE(kernel_candidates));
    if (!kernel_file) {
        error_report("raspi5: no kernel image found in FAT boot partition");
        goto fail;
    }
    initrd_file = r5_pick_file(&fs, cfg_initrd, initrd_candidates,
                               ARRAY_SIZE(initrd_candidates));
    if (!r5_fat_read_file(&fs, kernel_file, &kernel_data, &kernel_len)) {
        error_report("raspi5: failed to read kernel %s", kernel_file);
        goto fail;
    }
    if (initrd_file &&
        !r5_fat_read_file(&fs, initrd_file, &initrd_data, &initrd_len)) {
        error_report("raspi5: failed to read initramfs %s", initrd_file);
        goto fail;
    }

    {
        char *path = NULL;

        if (cfg_cmdline && *cfg_cmdline) {
            path = g_strdup(cfg_cmdline);
            if (path[0] == '/') {
                memmove(path, path + 1, strlen(path));
            }
        }
        if (path && r5_file_exists(&fs, path)) {
            cmdline = r5_read_text(&fs, path);
        }
        g_free(path);
        if (!cmdline) {
            cmdline = r5_read_text(&fs, "cmdline.txt");
        }
        if (!cmdline) {
            cmdline = r5_read_text(&fs, "boot/cmdline.txt");
        }
    }
    if (cmdline) {
        char *trimmed;
        for (char *p = cmdline; *p; p++) {
            if (*p == '\r' || *p == '\n') {
                *p = ' ';
            }
        }
        trimmed = r5_trim(cmdline);
        if (trimmed != cmdline) {
            memmove(cmdline, trimmed, strlen(trimmed) + 1);
        }
    }

    kernel_tmp = r5_write_temp("kernel", kernel_data, kernel_len);
    if (!kernel_tmp) {
        goto fail;
    }
    if (initrd_file) {
        initrd_tmp = r5_write_temp("initrd", initrd_data, initrd_len);
        if (!initrd_tmp) {
            unlink(kernel_tmp);
            g_free(kernel_tmp);
            goto fail;
        }
    }
    ms->kernel_filename = kernel_tmp;
    ms->initrd_filename = initrd_tmp;
    if (!ms->kernel_cmdline || !ms->kernel_cmdline[0]) {
        g_free(ms->kernel_cmdline);
        ms->kernel_cmdline = r5_prepare_cmdline(cmdline);
    }

    g_free(kernel_data);
    g_free(initrd_data);
    g_free(kernel_file);
    g_free(initrd_file);
    g_free(cmdline);
    g_free(cfg_kernel);
    g_free(cfg_initrd);
    g_free(cfg_cmdline);
    g_free(cfg.device_tree);
    if (cfg.overlays) g_ptr_array_free(cfg.overlays, TRUE);
    if (cfg.params) g_ptr_array_free(cfg.params, TRUE);
    return true;

fail:
    g_free(kernel_data);
    g_free(initrd_data);
    g_free(kernel_file);
    g_free(initrd_file);
    g_free(cmdline);
    g_free(cfg_kernel);
    g_free(cfg_initrd);
    g_free(cfg_cmdline);
    g_free(cfg.device_tree);
    if (cfg.overlays) g_ptr_array_free(cfg.overlays, TRUE);
    if (cfg.params) g_ptr_array_free(cfg.params, TRUE);
    return false;
}

const unsigned char *raspi5_qemu_dtb(size_t *len)
{
    if (r5_sd_dtb_data && r5_sd_dtb_len) {
        if (len) {
            *len = r5_sd_dtb_len;
        }
        return r5_sd_dtb_data;
    }
    if (len) {
        *len = sizeof(raspi5_qemu_dtb_data);
    }
    return raspi5_qemu_dtb_data;
}
