/*
 * Simulated secure BootROM for OpenWrt One / MT7981 teaching.
 *
 * - normal images keep SPINAND! / simple-BL2 behavior
 * - signed images use QBL2SIG wrapper (header 4KiB + payload), RSA-2048-PSS/SHA-256
 * - eFuse MMIO @ 0x1ff00000: [0] bit0 = fused, [4..0x23] = ROTPK SHA-256 (modulus BE)
 * - fused=0: secure boot disabled (accepts signed or unsigned images)
 * - fused=1: only valid signed images accepted
 */
typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long long u64;

#define UART0_BASE   0x11002000ULL
#define SNFI_BASE    0x11005000ULL
#define EFUSE_BASE   0x1ff00000ULL
#define IMAGE_BASE   0x00100000ULL
#define PRELOADER_DST 0x00201000ULL
#define BL2_PAGES    84
#define PAGE_SIZE    2048

#define WRAPPER_MAGIC0 0x324c4251u /* "QBL2" little endian */
#define WRAPPER_MAGIC1 0x00474953u /* "SIG\0" */

typedef struct {
    u32 h[8];
    u64 len;
    u8 buf[64];
    u32 buflen;
} sha256_ctx;

typedef u32 bn_t[64];

void *memcpy(void *dst, const void *src, u64 n)
{
    u8 *d = (u8 *)dst;
    const u8 *s = (const u8 *)src;
    while (n--) {
        *d++ = *s++;
    }
    return dst;
}

void *memset(void *dst, int c, u64 n)
{
    u8 *d = (u8 *)dst;
    while (n--) {
        *d++ = (u8)c;
    }
    return dst;
}

static void putc(char c)
{
    *(volatile u32 *)UART0_BASE = (u32)(u8)c;
}

static void puts(const char *s)
{
    while (*s) {
        putc(*s++);
    }
}

static inline u32 rd32le(const u8 *p)
{
    return (u32)p[0] | ((u32)p[1] << 8) | ((u32)p[2] << 16) | ((u32)p[3] << 24);
}

static inline u32 rotr32(u32 x, u32 n)
{
    return (x >> n) | (x << (32 - n));
}

static const u32 sha256_k[64] = {
    0x428a2f98u, 0x71374491u, 0xb5c0fbcfu, 0xe9b5dba5u,
    0x3956c25bu, 0x59f111f1u, 0x923f82a4u, 0xab1c5ed5u,
    0xd807aa98u, 0x12835b01u, 0x243185beu, 0x550c7dc3u,
    0x72be5d74u, 0x80deb1feu, 0x9bdc06a7u, 0xc19bf174u,
    0xe49b69c1u, 0xefbe4786u, 0x0fc19dc6u, 0x240ca1ccu,
    0x2de92c6fu, 0x4a7484aau, 0x5cb0a9dcu, 0x76f988dau,
    0x983e5152u, 0xa831c66du, 0xb00327c8u, 0xbf597fc7u,
    0xc6e00bf3u, 0xd5a79147u, 0x06ca6351u, 0x14292967u,
    0x27b70a85u, 0x2e1b2138u, 0x4d2c6dfcu, 0x53380d13u,
    0x650a7354u, 0x766a0abbu, 0x81c2c92eu, 0x92722c85u,
    0xa2bfe8a1u, 0xa81a664bu, 0xc24b8b70u, 0xc76c51a3u,
    0xd192e819u, 0xd6990624u, 0xf40e3585u, 0x106aa070u,
    0x19a4c116u, 0x1e376c08u, 0x2748774cu, 0x34b0bcb5u,
    0x391c0cb3u, 0x4ed8aa4au, 0x5b9cca4fu, 0x682e6ff3u,
    0x748f82eeu, 0x78a5636fu, 0x84c87814u, 0x8cc70208u,
    0x90befffau, 0xa4506cebu, 0xbef9a3f7u, 0xc67178f2u,
};

static void sha256_transform(sha256_ctx *ctx, const u8 *block)
{
    u32 w[64];
    u32 a, b, c, d, e, f, g, h;
    int i;

    for (i = 0; i < 16; i++) {
        w[i] = ((u32)block[i * 4] << 24) | ((u32)block[i * 4 + 1] << 16) |
               ((u32)block[i * 4 + 2] << 8) | (u32)block[i * 4 + 3];
    }
    for (i = 16; i < 64; i++) {
        u32 s0 = rotr32(w[i - 15], 7) ^ rotr32(w[i - 15], 18) ^ (w[i - 15] >> 3);
        u32 s1 = rotr32(w[i - 2], 17) ^ rotr32(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }

    a = ctx->h[0]; b = ctx->h[1]; c = ctx->h[2]; d = ctx->h[3];
    e = ctx->h[4]; f = ctx->h[5]; g = ctx->h[6]; h = ctx->h[7];

    for (i = 0; i < 64; i++) {
        u32 s1 = rotr32(e, 6) ^ rotr32(e, 11) ^ rotr32(e, 25);
        u32 ch = (e & f) ^ ((~e) & g);
        u32 t1 = h + s1 + ch + sha256_k[i] + w[i];
        u32 s0 = rotr32(a, 2) ^ rotr32(a, 13) ^ rotr32(a, 22);
        u32 maj = (a & b) ^ (a & c) ^ (b & c);
        u32 t2 = s0 + maj;

        h = g; g = f; f = e; e = d + t1;
        d = c; c = b; b = a; a = t1 + t2;
    }

    ctx->h[0] += a; ctx->h[1] += b; ctx->h[2] += c; ctx->h[3] += d;
    ctx->h[4] += e; ctx->h[5] += f; ctx->h[6] += g; ctx->h[7] += h;
}

static void sha256_init(sha256_ctx *ctx)
{
    ctx->h[0] = 0x6a09e667u;
    ctx->h[1] = 0xbb67ae85u;
    ctx->h[2] = 0x3c6ef372u;
    ctx->h[3] = 0xa54ff53au;
    ctx->h[4] = 0x510e527fu;
    ctx->h[5] = 0x9b05688cu;
    ctx->h[6] = 0x1f83d9abu;
    ctx->h[7] = 0x5be0cd19u;
    ctx->len = 0;
    ctx->buflen = 0;
}

static void sha256_update(sha256_ctx *ctx, const u8 *data, u32 len)
{
    ctx->len += len;
    while (len) {
        u32 take = 64 - ctx->buflen;
        if (take > len) {
            take = len;
        }
        memcpy(ctx->buf + ctx->buflen, data, take);
        ctx->buflen += take;
        data += take;
        len -= take;
        if (ctx->buflen == 64) {
            sha256_transform(ctx, ctx->buf);
            ctx->buflen = 0;
        }
    }
}

static void sha256_final(sha256_ctx *ctx, u8 out[32])
{
    u64 bitlen = ctx->len * 8;
    u32 i;

    ctx->buf[ctx->buflen++] = 0x80;
    if (ctx->buflen > 56) {
        while (ctx->buflen < 64) {
            ctx->buf[ctx->buflen++] = 0;
        }
        sha256_transform(ctx, ctx->buf);
        ctx->buflen = 0;
    }
    while (ctx->buflen < 56) {
        ctx->buf[ctx->buflen++] = 0;
    }
    for (i = 0; i < 8; i++) {
        ctx->buf[56 + i] = (u8)(bitlen >> (56 - i * 8));
    }
    sha256_transform(ctx, ctx->buf);
    for (i = 0; i < 8; i++) {
        out[i * 4] = (u8)(ctx->h[i] >> 24);
        out[i * 4 + 1] = (u8)(ctx->h[i] >> 16);
        out[i * 4 + 2] = (u8)(ctx->h[i] >> 8);
        out[i * 4 + 3] = (u8)ctx->h[i];
    }
}

static void sha256_buf(const u8 *data, u32 len, u8 out[32])
{
    sha256_ctx ctx;
    sha256_init(&ctx);
    sha256_update(&ctx, data, len);
    sha256_final(&ctx, out);
}

/* SHA-256 of the demo RSA-2048 modulus (big-endian bytes). */
static const u8 expected_rotpk_hash[32] = {
    0x32, 0x76, 0x3a, 0x9e, 0xa5, 0x02, 0x94, 0x06,
    0x45, 0xa4, 0x12, 0xc2, 0xc2, 0x8d, 0xe2, 0x27,
    0x50, 0x3e, 0x6f, 0x2d, 0x71, 0x9a, 0x94, 0x6b,
    0x2a, 0x60, 0x07, 0x26, 0xdf, 0xc2, 0xb1, 0xc0,
};

/* Demo RSA-2048 public modulus, little-endian 32-bit limbs. */
static const bn_t rsa_n = {
    0xa03801fdu, 0x122a0c74u, 0x4c3d6373u, 0xe53bb156u,
    0xfc95fcddu, 0x8af1652du, 0x99276491u, 0x6f8835c5u,
    0xaec7b797u, 0xead5cfcfu, 0xd1283bafu, 0x2e4ee02eu,
    0xf22508d1u, 0x19dba1e6u, 0x25911fc7u, 0xa7dd668eu,
    0x8261bc47u, 0xb24dea68u, 0x77484bf8u, 0x499289b2u,
    0x00e54977u, 0xbf52ce0cu, 0x1a87408au, 0xbae0bf38u,
    0x454183b0u, 0x735ead09u, 0x319ac082u, 0x9ffe9c83u,
    0x916632f4u, 0xb5150f13u, 0x5b108fd8u, 0xcf2b5e3cu,
    0xf21f6a9du, 0xe42d6e5fu, 0xd3d92b59u, 0xe7816e0fu,
    0xd80aea25u, 0x625859c2u, 0xda9598a7u, 0xf99652b4u,
    0xd013ca54u, 0x97b74871u, 0x09b59cc6u, 0x1cbda051u,
    0x79b059e3u, 0x909d96e9u, 0x223afe81u, 0x5e14d124u,
    0xeef02f22u, 0xad568479u, 0x12dad085u, 0x3ee37dd7u,
    0x4671ce9eu, 0xa3d72d98u, 0x5df9c78fu, 0x2808c721u,
    0xa925b6b0u, 0x1823ffc8u, 0x3e74143au, 0x67f6a979u,
    0xfaa5e29au, 0xaa13492eu, 0x3cd946edu, 0xbcc79f37u,
};

static int bn_cmp(const bn_t a, const bn_t b)
{
    int i;
    for (i = 63; i >= 0; i--) {
        if (a[i] > b[i]) {
            return 1;
        }
        if (a[i] < b[i]) {
            return -1;
        }
    }
    return 0;
}

static void bn_sub(bn_t out, const bn_t a, const bn_t b)
{
    u64 borrow = 0;
    int i;
    for (i = 0; i < 64; i++) {
        u64 av = a[i];
        u64 bv = (u64)b[i] + borrow;
        if (av >= bv) {
            out[i] = (u32)(av - bv);
            borrow = 0;
        } else {
            out[i] = (u32)(((1ULL << 32) + av) - bv);
            borrow = 1;
        }
    }
}

static void bn_double_mod(bn_t a)
{
    bn_t out;
    u64 carry = 0;
    int i;
    for (i = 0; i < 64; i++) {
        u64 v = ((u64)a[i] << 1) | carry;
        out[i] = (u32)v;
        carry = v >> 32;
    }
    if (carry || bn_cmp(out, rsa_n) >= 0) {
        bn_t tmp;
        bn_sub(tmp, out, rsa_n);
        memcpy(out, tmp, sizeof(bn_t));
    }
    memcpy(a, out, sizeof(bn_t));
}

static void mont_mul(bn_t out, const bn_t a, const bn_t b)
{
    u32 t[130];
    u32 n0inv;
    u32 inv;
    int i, j;

    memset(t, 0, sizeof(t));

    for (i = 0; i < 64; i++) {
        u64 carry = 0;
        for (j = 0; j < 64; j++) {
            u64 sum = (u64)t[i + j] + (u64)a[i] * b[j] + carry;
            t[i + j] = (u32)sum;
            carry = sum >> 32;
        }
        j = i + 64;
        while (carry) {
            u64 sum = (u64)t[j] + carry;
            t[j] = (u32)sum;
            carry = sum >> 32;
            j++;
        }
    }

    inv = 1;
    for (i = 0; i < 5; i++) {
        inv *= 2u - rsa_n[0] * inv;
    }
    n0inv = (u32)(0u - inv);

    for (i = 0; i < 64; i++) {
        u32 m = t[i] * n0inv;
        u64 carry = 0;
        for (j = 0; j < 64; j++) {
            u64 sum = (u64)t[i + j] + (u64)m * rsa_n[j] + carry;
            t[i + j] = (u32)sum;
            carry = sum >> 32;
        }
        j = i + 64;
        while (carry) {
            u64 sum = (u64)t[j] + carry;
            t[j] = (u32)sum;
            carry = sum >> 32;
            j++;
        }
    }

    {
        bn_t r;
        u32 top = t[128];
        for (i = 0; i < 64; i++) {
            r[i] = t[64 + i];
        }
        if (top || bn_cmp(r, rsa_n) >= 0) {
            bn_t tmp;
            bn_sub(tmp, r, rsa_n);
            for (i = 0; i < 64; i++) {
                r[i] = tmp[i];
            }
        }
        memcpy(out, r, sizeof(bn_t));
    }
}

static void bn_from_be(bn_t out, const u8 in[256])
{
    int i;
    for (i = 0; i < 64; i++) {
        int p = 252 - i * 4;
        out[i] = ((u32)in[p] << 24) | ((u32)in[p + 1] << 16) |
                 ((u32)in[p + 2] << 8) | (u32)in[p + 3];
    }
}

static void bn_to_be(u8 out[256], const bn_t in)
{
    int i;
    for (i = 0; i < 64; i++) {
        int p = 252 - i * 4;
        out[p] = (u8)(in[i] >> 24);
        out[p + 1] = (u8)(in[i] >> 16);
        out[p + 2] = (u8)(in[i] >> 8);
        out[p + 3] = (u8)in[i];
    }
}

static int rsa_pss_verify_digest(const u8 digest[32], const u8 sig[256], u8 em[256])
{
    bn_t s, one, r2, base, res, tmp;
    int i, bit;

    bn_from_be(s, sig);
    if (bn_cmp(s, rsa_n) >= 0) {
        return 0;
    }

    memset(one, 0, sizeof(one));
    one[0] = 1;
    memset(r2, 0, sizeof(r2));
    r2[0] = 1;
    for (i = 0; i < 4096; i++) {
        bn_double_mod(r2);
    }

    mont_mul(base, s, r2);
    mont_mul(res, one, r2);
    for (bit = 16; bit >= 0; bit--) {
        mont_mul(tmp, res, res);
        memcpy(res, tmp, sizeof(bn_t));
        if ((65537u >> bit) & 1u) {
            mont_mul(tmp, res, base);
            memcpy(res, tmp, sizeof(bn_t));
        }
    }
    mont_mul(tmp, res, one);
    bn_to_be(em, tmp);

    return 1;
}

static void mgf1_sha256(const u8 *seed, u32 seed_len, u8 *mask, u32 mask_len)
{
    u8 cnt[4];
    u8 block[32];
    u32 counter = 0;
    u32 pos = 0;
    u32 i;

    while (pos < mask_len) {
        sha256_ctx ctx;
        cnt[0] = (u8)(counter >> 24);
        cnt[1] = (u8)(counter >> 16);
        cnt[2] = (u8)(counter >> 8);
        cnt[3] = (u8)counter;
        sha256_init(&ctx);
        sha256_update(&ctx, seed, seed_len);
        sha256_update(&ctx, cnt, 4);
        sha256_final(&ctx, block);
        for (i = 0; i < 32 && pos < mask_len; i++) {
            mask[pos++] = block[i];
        }
        counter++;
    }
}

static int verify_pss(const u8 digest[32], const u8 sig[256])
{
    u8 em[256];
    u8 db[223];
    u8 mask[223];
    u8 mprime[72];
    u8 h2[32];
    int i;

    if (!rsa_pss_verify_digest(digest, sig, em)) {
        return 0;
    }
    if (em[255] != 0xbcu || (em[0] & 0x80u) != 0) {
        return 0;
    }

    mgf1_sha256(em + 223, 32, mask, 223);
    for (i = 0; i < 223; i++) {
        db[i] = (u8)(em[i] ^ mask[i]);
    }
    db[0] &= 0x7fu;

    for (i = 0; i < 190; i++) {
        if (db[i] != 0) {
            return 0;
        }
    }
    if (db[190] != 0x01u) {
        return 0;
    }

    memset(mprime, 0, 8);
    memcpy(mprime + 8, digest, 32);
    memcpy(mprime + 40, db + 191, 32);
    sha256_buf(mprime, sizeof(mprime), h2);

    for (i = 0; i < 32; i++) {
        if (h2[i] != em[223 + i]) {
            return 0;
        }
    }
    return 1;
}

static int efuse_fused(void)
{
    return (*(volatile u32 *)EFUSE_BASE) & 1u;
}

static int check_rotpk_hash(void)
{
    int i;
    for (i = 0; i < 8; i++) {
        u32 w = *(volatile u32 *)(EFUSE_BASE + 4 + i * 4);
        u32 expect = (u32)expected_rotpk_hash[i * 4] |
                     ((u32)expected_rotpk_hash[i * 4 + 1] << 8) |
                     ((u32)expected_rotpk_hash[i * 4 + 2] << 16) |
                     ((u32)expected_rotpk_hash[i * 4 + 3] << 24);
        if (w != expect) {
            return 0;
        }
    }
    return 1;
}

#define NFI_SCRATCH_BASE 0x00130000ULL
#define NFI_PAGE_STRIDE  2112u

static inline u32 nfi_rd32(u32 off)
{
    return *(volatile u32 *)(SNFI_BASE + off);
}

static inline void nfi_wr32(u32 off, u32 val)
{
    *(volatile u32 *)(SNFI_BASE + off) = val;
}

static inline void nfi_wr16(u32 off, u16 val)
{
    *(volatile u16 *)(SNFI_BASE + off) = val;
}

static void snfi_mac_page_cmd(u32 page, u8 cmd)
{
    volatile u8 *gp = (volatile u8 *)(SNFI_BASE + 0x800u);

    gp[0] = cmd;
    gp[1] = (u8)(page >> 16);
    gp[2] = (u8)(page >> 8);
    gp[3] = (u8)page;
    nfi_wr32(0x504, 4);  /* SNF_MAC_OUTL */
    nfi_wr32(0x508, 0);  /* SNF_MAC_INL */
    nfi_wr32(0x500, 0x0cu); /* SF_MAC_EN | SF_TRIG */
    while ((nfi_rd32(0x500) & 2u) == 0) { /* WIP_READY */ }
    while (nfi_rd32(0x500) & 1u) { /* WIP */ }
}

static int snfi_read_image(void)
{
    u8 *dst = (u8 *)IMAGE_BASE;
    volatile u8 *scratch = (volatile u8 *)NFI_SCRATCH_BASE;
    int page;

    for (page = 0; page < BL2_PAGES; page++) {
        u32 sta;
        int i;

        snfi_mac_page_cmd((u32)page, 0x13u);

        /* NFI custom raw DMA read: 2K data + 64B OOB -> scratch */
        nfi_wr32(0x008, 0x2000u);  /* NFI_CON: 2 sectors */
        nfi_wr16(0x000, 0x6007u);  /* NFI_CNFG: CUST|DMA_BURST|READ|DMA */
        nfi_wr32(0x080, (u32)NFI_SCRATCH_BASE); /* NFI_STRADDR */
        nfi_wr32(0x010, 0x80000100u); /* NFI_INTR_EN */
        nfi_wr16(0x020, 0);        /* NFI_CMD = DUMMY_READ */
        nfi_wr32(0x008, nfi_rd32(0x008) | 0x100u); /* CON_BRD */
        nfi_wr16(0x040, 1);        /* NFI_STRDATA = STR_DATA */

        do {
            sta = nfi_rd32(0x550); /* SNF_STA_CTL1 */
        } while ((sta & (1u << 27)) == 0); /* CUS_READ_DONE */
        if (sta & (1u << 29)) {    /* simplified ECC/DMA error */
            puts("BootROM secure: ECC ERROR on NAND page read, abort\n");
            return 0;
        }
        nfi_wr32(0x550, (1u << 27) | (1u << 29));
        nfi_wr32(0x014, 0x100u);   /* clear CUS_READ interrupt */
        nfi_wr32(0x010, 0);
        nfi_wr32(0x008, 0);
        nfi_wr16(0x000, 0);

        if (page == 0 && scratch[2048] != 0xffu) {
            puts("BootROM secure: BAD BLOCK marker on page 0, abort\n");
            return 0;
        }
        for (i = 0; i < PAGE_SIZE; i++) {
            dst[page * PAGE_SIZE + i] = scratch[i];
        }
    }
    return 1;
}

static void copy_and_jump(u64 dst, const u8 *src, u32 len)
{
    u8 *d = (u8 *)dst;
    u32 i;
    for (i = 0; i < len; i++) {
        d[i] = src[i];
    }
#ifndef HOST_TEST
    __asm__ volatile("dsb sy\nisb" ::: "memory");
    ((void (*)(void))dst)();
#endif
}

static void halt_forever(void)
{
#ifndef HOST_TEST
    for (;;) {
        __asm__ volatile("wfi");
    }
#endif
}

static int is_signed_wrapper(const u8 *hdr)
{
    return rd32le(hdr) == WRAPPER_MAGIC0 && rd32le(hdr + 4) == WRAPPER_MAGIC1;
}

void bootrom_verify_main(void)
{
    const u8 *img = (const u8 *)IMAGE_BASE;
    int fused;

    puts("BootROM secure: SPI-NAND page read 84x2048B -> SRAM@0x00100000\n");
    if (!snfi_read_image()) {
        halt_forever();
    }

    fused = efuse_fused();
    if (fused) {
        puts("BootROM secure: eFuse FUSED, secure boot enabled\n");
        if (!check_rotpk_hash()) {
            puts("BootROM secure: ROTPK hash mismatch, abort\n");
            halt_forever();
        }
    } else {
        puts("BootROM secure: eFuse NOT fused, secure boot disabled\n");
    }

    if (is_signed_wrapper(img)) {
        u32 version = rd32le(img + 8);
        u32 header_size = rd32le(img + 12);
        u32 payload_offset = rd32le(img + 16);
        u32 payload_size = rd32le(img + 20);
        u32 payload_dest = rd32le(img + 24);
        u32 sig_alg = rd32le(img + 28);
        u32 hash_alg = rd32le(img + 32);

        if (version != 1 || header_size != 0x1000u ||
            payload_offset != 0x1000u || payload_size == 0 ||
            payload_offset + payload_size > BL2_PAGES * PAGE_SIZE ||
            (payload_dest != 0x00100000u && payload_dest != 0x00201000u) ||
            sig_alg != 1u || hash_alg != 1u) {
            puts("BootROM secure: malformed signed image header, abort\n");
            halt_forever();
        }

        if (fused) {
            sha256_ctx ctx;
            u8 digest[32];
            const u8 *sig = img + 0x40;

            sha256_init(&ctx);
            sha256_update(&ctx, img, 64);
            sha256_update(&ctx, img + payload_offset, payload_size);
            sha256_final(&ctx, digest);

            if (!verify_pss(digest, sig)) {
                puts("BootROM secure: signature INVALID, abort\n");
                halt_forever();
            }
            puts("BootROM secure: signature OK\n");
        } else {
            puts("BootROM secure: skipping signature check (not fused)\n");
        }

        copy_and_jump(payload_dest, img + payload_offset, payload_size);
        halt_forever();
    }

    if (fused) {
        puts("BootROM secure: unsigned image rejected (eFuse fused), abort\n");
        halt_forever();
    }

    /* Unfused: legacy unsigned behavior. */
    if (rd32le(img) == 0x4e495053u && rd32le(img + 4) == 0x21444e41u) {
        copy_and_jump(PRELOADER_DST, img + 0xb00, 0x28800u);
        halt_forever();
    }
    copy_and_jump(IMAGE_BASE, img, 0);
    halt_forever();
}
