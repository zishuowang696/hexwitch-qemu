/*
 * Minimal MT7986/MT7988 FIP BootROM: read the GPT fip partition through
 * mtk-msdc and jump to BL31/U-Boot. QEMU RAM is pre-initialized, so this
 * stage intentionally skips the official preloader DDR calibration.
 */
typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long long u64;

#ifndef UART0_BASE
#define UART0_BASE 0x11002000ULL
#endif
#ifndef BOOTROM_LABEL
#define BOOTROM_LABEL "MT7986"
#endif
#define MSDC_BASE  0x11230000ULL

#define MSDC_CFG       0x00
#define MSDC_INT       0x0c
#define MSDC_INTEN     0x10
#define MSDC_FIFOCS    0x14
#define SDC_CMD        0x34
#define SDC_ARG        0x38
#define SDC_BLK_NUM    0x50
#define MSDC_DMA_SA    0x90
#define MSDC_DMA_CTRL  0x98
#define MSDC_DMA_CFG   0x9c

#define INT_CMDRDY     (1u << 8)
#define INT_XFER_COMPL (1u << 12)

#define GPD_ADDR 0x00100000ULL
#define BD_ADDR  0x00100040ULL
#define SECT_ADDR 0x00100200ULL
#define GPT_ADDR  0x00101000ULL
#define GPT_CAP   0x8000u

static volatile u32 *reg(u64 base, u32 off)
{
    return (volatile u32 *)(base + off);
}

static void putc(char c)
{
    *reg(UART0_BASE, 0) = (u32)(u8)c;
}

static void puts(const char *s)
{
    while (*s) {
        putc(*s++);
    }
}

static void puthex(u32 v)
{
    static const char hex[] = "0123456789abcdef";
    int i;
    for (i = 28; i >= 0; i -= 4) {
        putc(hex[(v >> i) & 0xf]);
    }
}

static void die(const char *msg)
{
    puts("MT7986 BootROM: ");
    puts(msg);
    puts("\n");
    for (;;) {
        __asm__ volatile("wfi");
    }
}

static inline u32 rd32(const void *p)
{
    return *(const volatile u32 *)p;
}

static inline u32 ld32le(const u8 *p)
{
    return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
}

static inline u64 ld64le(const u8 *p)
{
    return (u64)ld32le(p) | ((u64)ld32le(p + 4) << 32);
}

static void *memcpy(void *d, const void *s, u64 n)
{
    u8 *dp = d;
    const u8 *sp = s;
    while (n--) {
        *dp++ = *sp++;
    }
    return d;
}

static void clear_int(u32 bits)
{
    *reg(MSDC_BASE, MSDC_INT) = bits;
}

static u32 wait_int(u32 mask)
{
    u32 v;
    do {
        v = *reg(MSDC_BASE, MSDC_INT);
    } while (!(v & mask));
    return v;
}

static void msdc_cmd(u32 raw, u32 arg)
{
    clear_int(0xffffffffu);
    *reg(MSDC_BASE, SDC_ARG) = arg;
    *reg(MSDC_BASE, SDC_CMD) = raw;
    wait_int(INT_CMDRDY);
    clear_int(INT_CMDRDY);
}

static void msdc_read_blocks(u64 byte_off, u32 blocks, u64 dst)
{
    volatile u32 *gpd = (volatile u32 *)GPD_ADDR;
    volatile u32 *bd = (volatile u32 *)BD_ADDR;
    u32 done = 0;

    while (done < blocks) {
        u32 n = blocks - done;
        if (n > 64) {
            n = 64;
        }
        gpd[0] = 2; /* BDP */
        gpd[1] = 0;
        gpd[2] = (u32)BD_ADDR;
        gpd[3] = 0;
        gpd[4] = 0;
        gpd[5] = 0;
        gpd[6] = 0;
        bd[0] = 1; /* EOL */
        bd[1] = 0;
        bd[2] = (u32)(dst + (u64)done * 512);
        bd[3] = n * 512;

        *reg(MSDC_BASE, SDC_BLK_NUM) = n;
        msdc_cmd(0x22001092u, (u32)(byte_off + (u64)done * 512));
        *reg(MSDC_BASE, MSDC_DMA_SA) = (u32)GPD_ADDR;
        *reg(MSDC_BASE, MSDC_DMA_CFG) = 2;
        clear_int(INT_XFER_COMPL);
        *reg(MSDC_BASE, MSDC_DMA_CTRL) = 1;
        wait_int(INT_XFER_COMPL);
        clear_int(INT_XFER_COMPL);
        done += n;
    }
}

static int name_eq_fip(const u8 *p)
{
    return p[0] == 'f' && p[1] == 0 && p[2] == 'i' && p[3] == 0 &&
           p[4] == 'p' && p[5] == 0 && p[6] == 0 && p[7] == 0;
}

static u64 find_partition(const char *name, u64 *size_out)
{
    u8 *hdr = (u8 *)SECT_ADDR;
    u8 *ents = (u8 *)GPT_ADDR;
    u64 ent_lba;
    u32 nents, esz, total, i;
    u64 found = 0;

    msdc_read_blocks(512, 1, SECT_ADDR);
    if (hdr[0] != 'E' || hdr[1] != 'F' || hdr[2] != 'I' || hdr[3] != ' ' ||
        hdr[4] != 'P' || hdr[5] != 'A' || hdr[6] != 'R' || hdr[7] != 'T') {
        die("no GPT header");
    }
    ent_lba = ld64le(hdr + 72);
    nents = ld32le(hdr + 80);
    esz = ld32le(hdr + 84);
    total = nents * esz;
    if (esz < 128 || total > GPT_CAP) {
        die("bad GPT entries");
    }
    {
        u64 off = ent_lba * 512;
        u32 blocks = (total + 511) >> 9;
        msdc_read_blocks(off, blocks, GPT_ADDR);
    }
    for (i = 0; i < nents; i++) {
        u8 *e = ents + i * esz;
        if (name[0] == 'f' && name_eq_fip(e + 56)) {
            found = ld64le(e + 32);
            if (size_out) {
                *size_out = (ld64le(e + 40) - found + 1) * 512;
            }
            return found * 512;
        }
    }
    return 0;
}

static int uuid_eq(const u8 *a, const u8 *b)
{
    int i;
    for (i = 0; i < 16; i++) {
        if (a[i] != b[i]) return 0;
    }
    return 1;
}

static const u8 uuid_bl31[16] = {
    0x47, 0xd4, 0x08, 0x6d, 0x4c, 0xfe, 0x98, 0x46,
    0x9b, 0x95, 0x29, 0x50, 0xcb, 0xbd, 0x5a, 0x00,
};
static const u8 uuid_bl33[16] = {
    0xd6, 0xd0, 0xee, 0xa7, 0xfc, 0xea, 0xd5, 0x4b,
    0x97, 0x82, 0x99, 0x34, 0xf2, 0x34, 0xb6, 0xe4,
};

static void load_entry(u64 fip_base, const u8 *e, u64 dst)
{
    u64 off = ld64le(e + 16);
    u64 size = ld64le(e + 24);
    u64 aligned = fip_base + (off & ~511ULL);
    u32 skip = (u32)(off & 511);
    u32 blocks = (u32)((size + skip + 511) >> 9);

    msdc_read_blocks(aligned, blocks, dst - skip);
}

void bootmain(void)
{
    u64 fip_base;
    u8 *hdr = (u8 *)SECT_ADDR;
    int i;

    puts(BOOTROM_LABEL " BootROM: MSDC eMMC -> GPT fip -> BL31/U-Boot\n");
    *reg(MSDC_BASE, MSDC_CFG) = 3;
    *reg(MSDC_BASE, MSDC_INTEN) = 0;
    *reg(MSDC_BASE, MSDC_FIFOCS) = 0x80000000u;
    clear_int(0xffffffffu);

    msdc_cmd(0x00000000u, 0);        /* CMD0 */
    msdc_cmd(0x00000181u, 0x40ff8080u); /* CMD1 */
    msdc_cmd(0x00000102u, 0);        /* CMD2 */
    msdc_cmd(0x00000083u, 0x00010000u); /* CMD3 RCA 1 */
    msdc_cmd(0x00000187u, 0x00010000u); /* CMD7 select */

    fip_base = find_partition("fip", 0);
    if (!fip_base) {
        die("fip partition not found");
    }
    puts("fip at 0x");
    puthex((u32)fip_base);
    puts("\n");

    msdc_read_blocks(fip_base, 1, SECT_ADDR);
    if (ld32le(hdr) != 0xaa640001u) {
        die("bad FIP magic");
    }
    for (i = 0; i < 8; i++) {
        u8 *e = hdr + 0x10 + i * 0x28;
        u32 allz = 1;
        int k;
        for (k = 0; k < 16; k++) {
            if (e[k]) allz = 0;
        }
        if (allz) break;
        if (uuid_eq(e, uuid_bl31)) {
            puts("loading BL31\n");
            load_entry(fip_base, e, 0x43001000ULL);
        } else if (uuid_eq(e, uuid_bl33)) {
            puts("loading U-Boot\n");
            load_entry(fip_base, e, 0x41e00000ULL);
        }
    }
    puts("jump BL31\n");
    __asm__ volatile(
        "mov x0, xzr\n"
        "mov x1, xzr\n"
        "mov x2, xzr\n"
        "mov x3, xzr\n"
        "mov x4, %0\n"
        "br x4\n"
        :
        : "r"(0x43001000ULL)
        : "x0", "x1", "x2", "x3", "x4");
}
