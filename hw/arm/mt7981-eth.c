/*
 * MediaTek MT7981 Ethernet model: MDIO/PHY, SGMII PCS and QDMA/PDMA data path
 *
 * The Linux mtk_eth_soc driver uses the MT7986 register layout with QDMA for
 * TX and PDMA for RX.  This model implements the descriptor rings used by
 * that driver and connects GMAC1 (eth0, WAN) and GMAC2 (eth1, LAN) to QEMU
 * net clients.  On the QEMU command line the two backends are named "wan"
 * and "lan" (for example -netdev user,id=wan -netdev user,id=lan,...).
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "qemu/osdep.h"
#include "qemu/units.h"
#include "qemu/bswap.h"
#include "qemu/log.h"
#include "hw/core/irq.h"
#include "hw/arm/mt7981-eth.h"
#include "qapi/error.h"
#include "net/net.h"
#include "system/dma.h"

#define HXNET_DBG(...) do { \
    if (getenv("HEXWITCH_NET_DEBUG")) { \
        fprintf(stderr, "HXNET " __VA_ARGS__); \
        fflush(stderr); \
    } \
} while (0)

/* Register offsets inside the 0x80000 frame-engine window. */
#define FE_MDIO_BASE        0x10000
#define FE_MDIO_PPSC        (FE_MDIO_BASE + 0x00)
#define FE_MDIO_IAC         (FE_MDIO_BASE + 0x04)
#define FE_MAC_MCR(mac)     (0x10100 + (mac) * 0x100)
#define FE_MAC_MSR(mac)     (0x10108 + (mac) * 0x100)

#define FE_PDMA_RX_PTR      0x4100
#define FE_PDMA_RX_CNT      0x4104
#define FE_PDMA_PCRX_PTR    0x4108
#define FE_PDMA_GLO_CFG     0x4204
#define FE_PDMA_RST_IDX     0x4208
#define FE_PDMA_IRQ_STATUS  0x4220
#define FE_PDMA_IRQ_MASK    0x4228

#define FE_QDMA_TX_IRQ_STS  0x4618
#define FE_QDMA_TX_IRQ_MSK  0x461c
#define FE_QDMA_GLO_CFG     0x4604
#define FE_QDMA_RST_IDX     0x4608
#define FE_QDMA_CTX_PTR     0x4700
#define FE_QDMA_DTX_PTR     0x4704
#define FE_QDMA_CRX_PTR     0x4710
#define FE_QDMA_DRX_PTR     0x4714

#define FE_TX_DMA_EN        (1u << 0)
#define FE_RX_DMA_EN        (1u << 2)
#define FE_TX_DONE_INT      (1u << 28)
#define FE_RX_DONE_INT      (1u << 30)

#define FE_TX_DESC_SIZE     32
#define FE_RX_DESC_SIZE     16
#define FE_QDMA_RING_SIZE   2048

#define TXD3_LS0            (1u << 30)
#define TXD3_OWNER_CPU      (1u << 31)
#define RXD2_DONE           (1u << 31)

#define PHY_BMSR_LINK       0x0004
#define PHY_BMSR_ANEG_DONE  0x0020
#define PHY_BMCR_RESET      0x8000
#define PHY_BMCR_ANRESTART  0x0200

static void mt7981_eth_update_irq(Mt7981EthState *s)
{
    qemu_set_irq(s->irq[1], (s->tx_irq_status & s->tx_irq_mask) != 0);
    qemu_set_irq(s->irq[2], (s->rx_irq_status & s->rx_irq_mask) != 0);
}

static bool mt7981_phy_link_up(Mt7981EthState *s, unsigned phy)
{
    int mac;

    if (phy == 15) {
        mac = 0;
    } else if (phy == 0) {
        mac = 1;
    } else {
        return false;
    }
    if (!s->nic[mac]) {
        return false;
    }
    return !qemu_get_queue(s->nic[mac])->link_down;
}

/* ------------------------------------------------------------------------- */
/* MDIO / PHY                                                                */

static uint16_t mt7981_phy_read_reg(Mt7981EthState *s, unsigned phy,
                                    unsigned reg)
{
    uint16_t val = s->phy_regs[phy][reg];

    if (reg == 1 && (phy == 0 || phy == 15)) {
        if (mt7981_phy_link_up(s, phy)) {
            val |= PHY_BMSR_LINK | PHY_BMSR_ANEG_DONE;
        } else {
            val &= ~(PHY_BMSR_LINK | PHY_BMSR_ANEG_DONE);
        }
    }
    return val;
}

static void mdio_exec(Mt7981EthState *s, uint32_t val)
{
    unsigned phy = (val >> 20) & 0x1f;
    unsigned reg = (val >> 25) & 0x1f;
    unsigned cmd = (val >> 18) & 0x3;
    unsigned start = (val >> 16) & 0x3;
    uint16_t data = val & 0xffff;
    uint16_t resp = 0;

    if (val & (1u << 31)) {
        if (start == 1) {
            if (reg == 13) {
                s->mmd_ctrl[phy] = data;
                s->mmd_dev[phy] = data & 0x1f;
            } else if (reg == 14) {
                if (cmd == 1) {
                    if (!(s->mmd_ctrl[phy] & 0xc000)) {
                        s->mmd_reg[phy] = data;
                    }
                } else if (cmd == 2) {
                    if (s->mmd_ctrl[phy] & 0xc000) {
                        unsigned dev = s->mmd_dev[phy];
                        unsigned mreg = s->mmd_reg[phy];
                        if (phy == 0 && dev == 30) {
                            if (mreg == 0x17b) {
                                resp = 0x1; /* cal clock ready */
                            } else if (mreg == 0x17a) {
                                resp = 0x100; /* cal complete */
                            }
                        } else if (phy == 15) {
                            if (dev == 30 && mreg == 0x8009) {
                                resp = 0x2; /* EN8811H FW status READY */
                            } else if (dev == 1 && mreg == 8) {
                                resp = 0x0200; /* PMA STAT2 EXTABle */
                            } else if (dev == 1 && mreg == 11) {
                                resp = 0x4000; /* PMA EXTABle NBT (2.5G) */
                            } else if (dev == 1 && mreg == 21) {
                                resp = 0x0001; /* NG EXTABle 2.5GBASE-T */
                            } else if (dev == 1 && mreg == 1) {
                                resp = mt7981_phy_link_up(s, phy) ?
                                       0x0004 : 0x0000;
                            } else if (dev == 7 && mreg == 1) {
                                resp = 0x0008; /* ANEG capable */
                            }
                        }
                    } else {
                        resp = s->phy_regs[phy][14];
                    }
                }
            } else if (cmd == 1) {
                if (reg == 0) {
                    /* RESET and ANRESTART are self-clearing in real PHYs. */
                    data &= ~(PHY_BMCR_RESET | PHY_BMCR_ANRESTART);
                }
                s->phy_regs[phy][reg] = data;
            } else if (cmd == 2) {
                resp = mt7981_phy_read_reg(s, phy, reg);
            }
        } else {
            if (cmd == 0) {
                s->mdio_c45_reg = data;
            } else if (cmd == 1) {
                s->phy_regs[phy][s->mdio_c45_reg & 0x1f] = data;
            } else if (cmd == 3) {
                resp = s->phy_regs[phy][s->mdio_c45_reg & 0x1f];
            }
        }
    }
    s->mdio_iac = (val & ~(1u << 31)) & ~0xffffu;
    s->mdio_iac |= resp;
}

static uint64_t mt7981_eth_pcs0_read(void *opaque, hwaddr addr, unsigned size)
{
    Mt7981EthState *s = opaque;

    if (addr == 0x4) {
        return 0x4d544950;
    }
    if (addr == 0x14) {
        return 0x00010000;
    }
    if (addr + size <= sizeof(s->pcs0_regs)) {
        return s->pcs0_regs[addr / 4];
    }
    return 0;
}

static void mt7981_eth_pcs0_write(void *opaque, hwaddr addr, uint64_t val,
                                  unsigned size)
{
    Mt7981EthState *s = opaque;

    if (addr + size <= sizeof(s->pcs0_regs)) {
        s->pcs0_regs[addr / 4] = (uint32_t)val;
    }
}

static uint64_t mt7981_eth_pcs1_read(void *opaque, hwaddr addr, unsigned size)
{
    Mt7981EthState *s = opaque;

    if (addr == 0x4) {
        return 0x4d544950;
    }
    if (addr == 0x14) {
        return 0x00010000;
    }
    if (addr + size <= sizeof(s->pcs1_regs)) {
        return s->pcs1_regs[addr / 4];
    }
    return 0;
}

static void mt7981_eth_pcs1_write(void *opaque, hwaddr addr, uint64_t val,
                                  unsigned size)
{
    Mt7981EthState *s = opaque;

    if (addr + size <= sizeof(s->pcs1_regs)) {
        s->pcs1_regs[addr / 4] = (uint32_t)val;
    }
}

static const MemoryRegionOps mt7981_eth_pcs0_ops = {
    .read = mt7981_eth_pcs0_read,
    .write = mt7981_eth_pcs0_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 4,
};

static const MemoryRegionOps mt7981_eth_pcs1_ops = {
    .read = mt7981_eth_pcs1_read,
    .write = mt7981_eth_pcs1_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .valid.min_access_size = 1,
    .valid.max_access_size = 4,
};

/* ------------------------------------------------------------------------- */
/* Checksum / TSO helpers                                                    */

static uint32_t csum_partial(const uint8_t *p, size_t len, uint32_t sum)
{
    while (len > 1) {
        sum += ((uint32_t)p[0] << 8) | p[1];
        p += 2;
        len -= 2;
    }
    if (len) {
        sum += (uint32_t)p[0] << 8;
    }
    return sum;
}

static uint16_t csum_fold(uint32_t sum)
{
    while (sum >> 16) {
        sum = (sum & 0xffff) + (sum >> 16);
    }
    return (uint16_t)~sum;
}

static uint32_t csum_pseudo(uint32_t sum, const uint8_t *src, const uint8_t *dst,
                            uint8_t proto, uint32_t len)
{
    sum = csum_partial(src, 16, sum);
    sum = csum_partial(dst, 16, sum);
    sum += (uint32_t)proto;
    sum += len >> 16;
    sum += len & 0xffff;
    return sum;
}

static inline uint16_t get_be16(const uint8_t *p)
{
    return ((uint16_t)p[0] << 8) | p[1];
}

static inline uint32_t get_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | p[3];
}

static inline void put_be16(uint8_t *p, uint16_t v)
{
    p[0] = v >> 8;
    p[1] = v & 0xff;
}

static inline void put_be32(uint8_t *p, uint32_t v)
{
    p[0] = v >> 24;
    p[1] = (v >> 16) & 0xff;
    p[2] = (v >> 8) & 0xff;
    p[3] = v & 0xff;
}

/*
 * Fill IPv4 header and TCP/UDP checksums for one (non-TSO) Ethernet frame.
 * The frame is modified in place.
 */
static void mtk_fix_checksums(uint8_t *frame, size_t len, size_t l3off)
{
    uint8_t *ip;
    size_t l4off, l4len;
    uint8_t proto;
    uint32_t sum;
    uint16_t csum;

    if (len < l3off + 20) {
        return;
    }
    ip = frame + l3off;
    if ((ip[0] >> 4) == 4) {
        size_t ihl = (ip[0] & 0x0f) * 4;
        size_t total;

        if (ihl < 20 || len < l3off + ihl || len < l3off + 20) {
            return;
        }
        total = get_be16(ip + 2);
        if (total < ihl || l3off + total > len) {
            total = len - l3off;
        }
        ip[10] = ip[11] = 0;
        put_be16(ip + 10, csum_fold(csum_partial(ip, ihl, 0)));
        proto = ip[9];
        l4off = l3off + ihl;
        l4len = total - ihl;
        if (proto == 6) {
            if (l4len < 20) {
                return;
            }
            frame[l4off + 16] = frame[l4off + 17] = 0;
            sum = csum_partial(ip + 12, 8, 0);
            sum += proto;
            sum += l4len;
            sum = csum_partial(frame + l4off, l4len, sum);
            put_be16(frame + l4off + 16, csum_fold(sum));
        } else if (proto == 17) {
            if (l4len < 8) {
                return;
            }
            frame[l4off + 6] = frame[l4off + 7] = 0;
            sum = csum_partial(ip + 12, 8, 0);
            sum += proto;
            sum += l4len;
            sum = csum_partial(frame + l4off, l4len, sum);
            csum = csum_fold(sum);
            if (csum == 0) {
                csum = 0xffff;
            }
            put_be16(frame + l4off + 6, csum);
        }
    } else if ((ip[0] >> 4) == 6) {
        size_t plen;
        uint8_t *tcp;

        if (len < l3off + 40) {
            return;
        }
        plen = get_be16(ip + 4);
        proto = ip[6];
        l4off = l3off + 40;
        if (plen > len - l4off) {
            plen = len - l4off;
        }
        l4len = plen;
        if (proto == 6) {
            if (l4len < 20) {
                return;
            }
            tcp = frame + l4off;
            tcp[16] = tcp[17] = 0;
            sum = csum_pseudo(0, ip + 8, ip + 24, proto, l4len);
            sum = csum_partial(tcp, l4len, sum);
            put_be16(tcp + 16, csum_fold(sum));
        } else if (proto == 17) {
            uint8_t *udp;

            if (l4len < 8) {
                return;
            }
            udp = frame + l4off;
            udp[6] = udp[7] = 0;
            sum = csum_pseudo(0, ip + 8, ip + 24, proto, l4len);
            sum = csum_partial(udp, l4len, sum);
            csum = csum_fold(sum);
            if (csum == 0) {
                csum = 0xffff;
            }
            put_be16(udp + 6, csum);
        }
    }
}

static void mtk_vlan_insert(uint8_t *frame, size_t *len, uint16_t tci)
{
    if (*len < 14 + 64) {
        return;
    }
    memmove(frame + 16, frame + 12, *len - 12);
    frame[12] = 0x81;
    frame[13] = 0x00;
    put_be16(frame + 14, tci);
    *len += 4;
}

static size_t mtk_l3_offset(const uint8_t *frame, size_t len)
{
    uint16_t eth_type;

    if (len < 14) {
        return 0;
    }
    eth_type = get_be16(frame + 12);
    if (eth_type == 0x8100 && len >= 18) {
        return 18;
    }
    return 14;
}

/*
 * Send a TSO frame, splitting TCP payload into MSS sized segments.  The Linux
 * driver stores the MSS in the TCP checksum field for GSO packets.
 */
static void mtk_send_tso(Mt7981EthState *s, uint8_t *frame, size_t len,
                         NetClientState *nc)
{
    size_t l3off = mtk_l3_offset(frame, len);
    uint8_t *ip, *tcp;
    size_t ihl, tcphlen, l4off, l4len, hdrlen, data_len, mss, off;
    uint32_t seq;
    uint8_t flags;
    bool ipv4;
    uint8_t *seg = NULL;

    if (l3off == 0 || len < l3off + 40) {
        return;
    }
    ip = frame + l3off;
    if ((ip[0] >> 4) == 4) {
        ipv4 = true;
        ihl = (ip[0] & 0x0f) * 4;
        if (ihl < 20 || len < l3off + ihl + 20 || ip[9] != 6) {
            goto plain;
        }
        l4off = l3off + ihl;
        l4len = get_be16(ip + 2);
        if (l4len < ihl || l3off + l4len > len) {
            l4len = len - l3off;
        }
        l4len -= ihl;
    } else if ((ip[0] >> 4) == 6) {
        ipv4 = false;
        ihl = 40;
        if (len < l3off + 40 + 20 || ip[6] != 6) {
            goto plain;
        }
        l4off = l3off + 40;
        l4len = get_be16(ip + 4);
        if (l4len > len - l4off) {
            l4len = len - l4off;
        }
    } else {
        goto plain;
    }

    tcp = frame + l4off;
    tcphlen = (tcp[12] >> 4) * 4;
    if (tcphlen < 20 || tcphlen > l4len) {
        goto plain;
    }
    data_len = l4len - tcphlen;
    mss = get_be16(tcp + 16);
    if (mss == 0 || mss > 65000) {
        goto plain;
    }
    if (data_len <= mss) {
        goto plain;
    }
    seq = get_be32(tcp + 4);
    flags = tcp[13];
    hdrlen = l4off + tcphlen;
    off = 0;
    seg = g_malloc0(65536);

    while (off < data_len) {
        size_t chunk = MIN(mss, data_len - off);
        size_t seglen = hdrlen + chunk;

        memcpy(seg, frame, hdrlen);
        memcpy(seg + hdrlen, tcp + tcphlen + off, chunk);
        put_be32(seg + l4off + 4, seq + (uint32_t)off);
        seg[l4off + 13] = (off + chunk < data_len) ?
                          (flags & ~0x09) : flags;
        seg[l4off + 16] = seg[l4off + 17] = 0;
        if (ipv4) {
            put_be16(seg + l3off + 2, (uint16_t)(ihl + tcphlen + chunk));
        } else {
            put_be16(seg + l3off + 4, (uint16_t)(tcphlen + chunk));
        }
        mtk_fix_checksums(seg, seglen, l3off);
        if (nc) {
            qemu_send_packet(nc, seg, seglen);
            s->tx_packets++;
        } else {
            s->tx_dropped++;
        }
        off += chunk;
    }
    g_free(seg);
    return;

plain:
    mtk_fix_checksums(frame, len, l3off);
    if (nc) {
        qemu_send_packet(nc, frame, len);
    } else {
        s->tx_dropped++;
    }
}

static void mtk_deliver_tx_frame(Mt7981EthState *s)
{
    size_t len = s->tx_frame_len;
    int mac = s->tx_frame_mac;
    uint8_t *frame = s->tx_frame;
    NetClientState *nc = NULL;

    if (len < 14 || len > MT7981_ETH_TX_FRAME_MAX) {
        s->tx_dropped++;
        return;
    }
    if (s->tx_frame_vlan) {
        mtk_vlan_insert(frame, &len, s->tx_frame_vlan_tci);
    }
    if (mac < 0 || mac >= MT7981_ETH_NUM_PORTS) {
        s->tx_dropped++;
        return;
    }
    if (s->nic[mac]) {
        nc = qemu_get_queue(s->nic[mac]);
    }
    if (s->tx_frame_tso) {
        mtk_send_tso(s, frame, len, nc);
    } else {
        if (s->tx_frame_csum) {
            mtk_fix_checksums(frame, len, mtk_l3_offset(frame, len));
        }
        if (nc) {
            qemu_send_packet(nc, frame, len);
            s->tx_packets++;
        } else {
            s->tx_dropped++;
        }
    }
}

/* ------------------------------------------------------------------------- */
/* QDMA TX                                                                   */

static void mtk_tx_ring_process(Mt7981EthState *s)
{
    uint32_t cur, end, count = 0;
    bool completed = false;

    if (!s->tx_dma_enabled || !s->tx_ring_base || !s->tx_ring_size) {
        return;
    }
    cur = s->tx_sw_head;
    end = s->tx_ctx_ptr;
    HXNET_DBG("tx process head=%08x end=%08x base=%08x\n", cur, end, s->tx_ring_base);
    if (cur == end) {
        return;
    }

    while (cur != end && count++ < s->tx_ring_size) {
        uint32_t d[8];
        uint32_t addr, next, txd3, txd4, txd5, txd6, plen;
        uint32_t le;

        if (dma_memory_read(&address_space_memory, cur, d, sizeof(d),
                            MEMTXATTRS_UNSPECIFIED)) {
            qemu_log_mask(LOG_GUEST_ERROR,
                          "mt7981-eth: TX descriptor read failed @0x%08x\n",
                          cur);
            break;
        }
        addr = le32_to_cpu(d[0]);
        next = le32_to_cpu(d[1]);
        txd3 = le32_to_cpu(d[2]);
        txd4 = le32_to_cpu(d[3]);
        txd5 = le32_to_cpu(d[4]);
        txd6 = le32_to_cpu(d[5]);
        plen = (txd3 >> 8) & 0xffff;
        HXNET_DBG("tx desc %08x addr=%08x next=%08x txd3=%08x txd4=%08x txd5=%08x plen=%u\n",
                  cur, addr, next, txd3, txd4, txd5, plen);

        if (s->tx_frame_len == 0) {
            unsigned fport = (txd4 >> 8) & 0xf;

            s->tx_frame_mac = (fport == 1) ? 0 : (fport == 2) ? 1 : -1;
            s->tx_frame_csum = (txd5 & (0x7u << 28)) != 0;
            s->tx_frame_tso = (txd5 & (1u << 31)) != 0;
            s->tx_frame_vlan = (txd6 & (1u << 16)) != 0;
            s->tx_frame_vlan_tci = txd6 & 0xffff;
        }

        if (plen > 0 && plen <= MT7981_ETH_TX_FRAME_MAX - s->tx_frame_len) {
            if (dma_memory_read(&address_space_memory, addr,
                                s->tx_frame + s->tx_frame_len, plen,
                                MEMTXATTRS_UNSPECIFIED)) {
                qemu_log_mask(LOG_GUEST_ERROR,
                              "mt7981-eth: TX data read failed @0x%08x\n",
                              addr);
                s->tx_frame_len = 0;
                s->tx_dropped++;
            } else {
                s->tx_frame_len += plen;
            }
        } else {
            s->tx_frame_len = 0;
            s->tx_dropped++;
        }

        if (txd3 & TXD3_LS0) {
            mtk_deliver_tx_frame(s);
            s->tx_frame_len = 0;
            s->tx_frame_mac = -1;
            s->tx_frame_csum = false;
            s->tx_frame_tso = false;
            s->tx_frame_vlan = false;
        }

        /* Mark this descriptor as owned by the CPU, like QDMA completion. */
        le = cpu_to_le32(txd3 | TXD3_OWNER_CPU);
        dma_memory_write(&address_space_memory, cur + 8, &le, 4,
                         MEMTXATTRS_UNSPECIFIED);
        s->tx_drx_ptr = cur;
        s->tx_sw_head = next;
        cur = next;
        completed = true;
    }

    if (completed) {
        s->tx_irq_status |= FE_TX_DONE_INT;
        HXNET_DBG("tx completed count=%u drx=%08x irqmask=%08x\n",
                  count, s->tx_drx_ptr, s->tx_irq_mask);
        mt7981_eth_update_irq(s);
    }
}

/* ------------------------------------------------------------------------- */
/* PDMA RX                                                                   */

static bool mtk_can_receive(NetClientState *nc)
{
    Mt7981EthState *s = qemu_get_nic_opaque(nc);
    uint32_t d[4], desc;

    if (!s->rx_dma_enabled || !s->rx_ring_base || !s->rx_ring_size) {
        return false;
    }
    desc = s->rx_ring_base + s->rx_sw_idx * FE_RX_DESC_SIZE;
    if (dma_memory_read(&address_space_memory, desc, d, sizeof(d),
                        MEMTXATTRS_UNSPECIFIED)) {
        return false;
    }
    if (!le32_to_cpu(d[0]) || (le32_to_cpu(d[1]) & RXD2_DONE)) {
        return false;
    }
    return true;
}

static ssize_t mtk_receive(NetClientState *nc, const uint8_t *buf, size_t size)
{
    Mt7981EthState *s = qemu_get_nic_opaque(nc);
    uint32_t d[4], desc, len;
    int mac;

    if (s->nic[1] && nc == qemu_get_queue(s->nic[1])) {
        mac = 1;
    } else if (s->nic[0] && nc == qemu_get_queue(s->nic[0])) {
        mac = 0;
    } else {
        return -1;
    }

    if (size < 14 || size > 0x3fff || !s->rx_dma_enabled ||
        !s->rx_ring_base || !s->rx_ring_size) {
        s->rx_dropped++;
        return -1;
    }
    desc = s->rx_ring_base + s->rx_sw_idx * FE_RX_DESC_SIZE;
    if (dma_memory_read(&address_space_memory, desc, d, sizeof(d),
                        MEMTXATTRS_UNSPECIFIED)) {
        s->rx_dropped++;
        return -1;
    }
    if (!le32_to_cpu(d[0]) || (le32_to_cpu(d[1]) & RXD2_DONE)) {
        s->rx_dropped++;
        return -1;
    }
    if (dma_memory_write(&address_space_memory, le32_to_cpu(d[0]), buf, size,
                         MEMTXATTRS_UNSPECIFIED)) {
        s->rx_dropped++;
        return -1;
    }

    /* rxd3 and rxd4: source port is 1 for GMAC1 (eth0), 2 for GMAC2 (eth1). */
    d[2] = 0;
    d[3] = cpu_to_le32((uint32_t)(mac + 1) << 19);
    dma_memory_write(&address_space_memory, desc + 8, &d[2], 8,
                     MEMTXATTRS_UNSPECIFIED);

    /* rxd2: length in bits 16..29, RX_DMA_DONE in bit 31.  Write last. */
    len = cpu_to_le32(((uint32_t)size << 16) | RXD2_DONE);
    dma_memory_write(&address_space_memory, desc + 4, &len, 4,
                     MEMTXATTRS_UNSPECIFIED);

    s->rx_sw_idx = (s->rx_sw_idx + 1) % s->rx_ring_size;
    s->rx_irq_status |= FE_RX_DONE_INT;
    mt7981_eth_update_irq(s);
    s->rx_packets++;
    return size;
}

static void mtk_set_link(NetClientState *nc)
{
    /* PHY link state is derived from the live NIC state on MDIO reads. */
}

static void mtk_flush_queued_rx(Mt7981EthState *s)
{
    int i;

    for (i = 0; i < MT7981_ETH_NUM_PORTS; i++) {
        if (!s->nic[i]) {
            continue;
        }
        if (mtk_can_receive(qemu_get_queue(s->nic[i]))) {
            qemu_flush_queued_packets(qemu_get_queue(s->nic[i]));
        }
    }
}

static NetClientInfo net_mt7981_info = {
    .type = NET_CLIENT_DRIVER_NIC,
    .size = sizeof(NICState),
    .can_receive = mtk_can_receive,
    .receive = mtk_receive,
    .link_status_changed = mtk_set_link,
};

/* ------------------------------------------------------------------------- */
/* Frame-engine MMIO                                                         */

static uint64_t mt7981_eth_fe_read(void *opaque, hwaddr addr, unsigned size)
{
    Mt7981EthState *s = opaque;
    uint32_t off = addr & ~3u;
    uint32_t val;

    switch (off) {
    case FE_MDIO_IAC:
        return s->mdio_iac;
    case FE_PDMA_IRQ_STATUS:
        return s->rx_irq_status;
    case FE_PDMA_IRQ_MASK:
        return s->rx_irq_mask;
    case FE_PDMA_PCRX_PTR:
        return s->rx_cpu_idx;
    case FE_QDMA_TX_IRQ_STS:
        return s->tx_irq_status;
    case FE_QDMA_TX_IRQ_MSK:
        return s->tx_irq_mask;
    case FE_QDMA_DRX_PTR:
        return s->tx_drx_ptr;
    case FE_QDMA_CRX_PTR:
        return s->tx_crx_ptr;
    case FE_QDMA_CTX_PTR:
        return s->tx_ctx_ptr;
    case FE_QDMA_DTX_PTR:
        return s->tx_dtx_ptr;
    case FE_QDMA_GLO_CFG:
        return s->fe_regs[off / 4];
    default:
        break;
    }
    if (off == FE_MAC_MSR(0) || off == FE_MAC_MSR(1)) {
        unsigned mac = (off == FE_MAC_MSR(1));
        uint32_t mcr = s->fe_regs[FE_MAC_MCR(mac) / 4];

        val = 0;
        if (mcr & 1u) { /* MAC_MCR_FORCE_LINK */
            val |= 0x1 | 0x2 | 0x8; /* link, full duplex, 1000 Mbps */
        }
        return val;
    }
    if (off + 4 <= MT7981_ETH_FE_SIZE) {
        return s->fe_regs[off / 4];
    }
    return 0;
}

static void mt7981_eth_fe_write(void *opaque, hwaddr addr, uint64_t value,
                                unsigned size)
{
    Mt7981EthState *s = opaque;
    uint32_t off = addr & ~3u;
    uint32_t val = (uint32_t)value;

    if (off == FE_MDIO_IAC) {
        mdio_exec(s, val);
        return;
    }
    if (off + 4 > MT7981_ETH_FE_SIZE) {
        return;
    }
    if (off != FE_PDMA_IRQ_STATUS && off != FE_QDMA_TX_IRQ_STS) {
        s->fe_regs[off / 4] = val;
    }

    switch (off) {
    case FE_PDMA_RX_PTR:
        s->rx_ring_base = val;
        s->rx_sw_idx = 0;
        HXNET_DBG("rx_ptr base=%08x\n", val);
        break;
    case FE_PDMA_RX_CNT:
        if (val >= 8 && val <= 8192) {
            s->rx_ring_size = val;
        } else {
            s->rx_ring_size = FE_QDMA_RING_SIZE;
        }
        HXNET_DBG("rx_cnt size=%u\n", s->rx_ring_size);
        break;
    case FE_PDMA_PCRX_PTR:
        s->rx_cpu_idx = val;
        HXNET_DBG("pcrx cpu=%u sw=%u\n", val, s->rx_sw_idx);
        mtk_flush_queued_rx(s);
        break;
    case FE_PDMA_GLO_CFG:
        s->rx_dma_enabled = (val & FE_RX_DMA_EN) != 0;
        HXNET_DBG("pdma_glo=%08x rx_en=%d\n", val, s->rx_dma_enabled);
        if (s->rx_dma_enabled) {
            mtk_flush_queued_rx(s);
        }
        break;
    case FE_PDMA_RST_IDX:
        break;
    case FE_PDMA_IRQ_MASK: {
        bool was_enabled = (s->rx_irq_mask & FE_RX_DONE_INT) != 0;

        s->rx_irq_mask = val;
        HXNET_DBG("pdma_irq_mask=%08x status=%08x\n", val, s->rx_irq_status);
        mt7981_eth_update_irq(s);
        if (!was_enabled && (s->rx_irq_mask & FE_RX_DONE_INT)) {
            mtk_flush_queued_rx(s);
        }
        break;
    }
    case FE_PDMA_IRQ_STATUS:
        s->rx_irq_status &= ~val;
        s->fe_regs[off / 4] = s->rx_irq_status;
        HXNET_DBG("pdma_irq_status clear=%08x -> %08x\n", val, s->rx_irq_status);
        mt7981_eth_update_irq(s);
        break;
    case FE_QDMA_GLO_CFG:
        s->tx_dma_enabled = (val & FE_TX_DMA_EN) != 0;
        HXNET_DBG("qdma_glo=%08x tx_en=%d\n", val, s->tx_dma_enabled);
        if (!s->tx_dma_enabled) {
            s->tx_frame_len = 0;
        }
        break;
    case FE_QDMA_RST_IDX:
        break;
    case FE_QDMA_TX_IRQ_MSK:
        s->tx_irq_mask = val;
        HXNET_DBG("tx_irq_mask=%08x status=%08x\n", val, s->tx_irq_status);
        mt7981_eth_update_irq(s);
        break;
    case FE_QDMA_TX_IRQ_STS:
        s->tx_irq_status &= ~val;
        s->fe_regs[off / 4] = s->tx_irq_status;
        HXNET_DBG("tx_irq_status clear=%08x -> %08x\n", val, s->tx_irq_status);
        mt7981_eth_update_irq(s);
        break;
    case FE_QDMA_DTX_PTR:
        s->tx_dtx_ptr = val;
        s->tx_ring_base = val;
        s->tx_ring_size = FE_QDMA_RING_SIZE;
        s->tx_sw_head = val;
        s->tx_ctx_ptr = val;
        s->tx_frame_len = 0;
        HXNET_DBG("dtx_ptr base=%08x\n", val);
        break;
    case FE_QDMA_CTX_PTR:
        s->tx_ctx_ptr = val;
        HXNET_DBG("ctx_ptr=%08x\n", val);
        mtk_tx_ring_process(s);
        break;
    case FE_QDMA_CRX_PTR:
        s->tx_crx_ptr = val;
        break;
    case FE_QDMA_DRX_PTR:
        s->tx_drx_ptr = val;
        HXNET_DBG("drx_ptr=%08x\n", val);
        break;
    default:
        break;
    }
}

static const MemoryRegionOps mt7981_eth_fe_ops = {
    .read = mt7981_eth_fe_read,
    .write = mt7981_eth_fe_write,
    .endianness = DEVICE_LITTLE_ENDIAN,
    .impl.min_access_size = 4,
    .impl.max_access_size = 4,
    .valid.min_access_size = 1,
    .valid.max_access_size = 4,
};

/* ------------------------------------------------------------------------- */
/* Device lifecycle                                                          */

static void mt7981_eth_realize(DeviceState *dev, Error **errp)
{
    Mt7981EthState *s = MT7981_ETH(dev);
    static const uint16_t phy_id_mt7981[2] = { 0x03a2, 0x9461 };
    static const uint16_t phy_id_en8811h[2] = { 0x03a2, 0xa411 };
    static const uint8_t nic_mac[MT7981_ETH_NUM_PORTS][6] = {
        { 0x02, 0x11, 0x22, 0x33, 0x44, 0x55 }, /* eth0 / WAN */
        { 0x02, 0x11, 0x22, 0x33, 0x44, 0x56 }, /* eth1 / LAN */
    };
    static const char *const netdev_ids[MT7981_ETH_NUM_PORTS] = {
        "wan", "lan",
    };
    int i;

    s->fe_regs = g_new0(uint32_t, MT7981_ETH_FE_SIZE / 4);

    memcpy(&s->phy_regs[0][2], phy_id_mt7981, sizeof(phy_id_mt7981));
    memcpy(&s->phy_regs[15][2], phy_id_en8811h, sizeof(phy_id_en8811h));
    for (int phy = 0; phy < 32; phy += 15) {
        s->phy_regs[phy][0] = 0x1140;
        s->phy_regs[phy][1] = (phy == 0) ? 0xf86d : 0x786d;
        s->phy_regs[phy][4] = 0x01e1;
        s->phy_regs[phy][5] = 0x01e1;
        s->phy_regs[phy][9] = 0x0300;
        s->phy_regs[phy][10] = 0x0300;
    }
    /* EN8811H vendor speed status: 2500 Mbps (bits 2..4). */
    s->phy_regs[15][0x1d] = 0x0c;

    memory_region_init_io(&s->fe_mmio, OBJECT(s), &mt7981_eth_fe_ops, s,
                          "mt7981-eth.fe", MT7981_ETH_FE_SIZE);
    /*
     * FE+0x40000..FE+0x7ffff is 256 KiB of internal SRAM which the Linux
     * driver allocates its DMA descriptor rings from (legacy DT fallback).
     * It must behave as RAM, including 8/16 byte accesses, and is visible to
     * both the guest CPU and the descriptor DMA helpers.
     */
    memory_region_init_ram(&s->sram, OBJECT(s), "mt7981-eth.sram",
                           0x40000, &error_fatal);
    memory_region_add_subregion_overlap(&s->fe_mmio, 0x40000, &s->sram, 1);
    memory_region_init_io(&s->pcs0_mmio, OBJECT(s), &mt7981_eth_pcs0_ops, s,
                          "mt7981-eth.pcs0", 0x1000);
    memory_region_init_io(&s->pcs1_mmio, OBJECT(s), &mt7981_eth_pcs1_ops, s,
                          "mt7981-eth.pcs1", 0x1000);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->fe_mmio);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->pcs0_mmio);
    sysbus_init_mmio(SYS_BUS_DEVICE(s), &s->pcs1_mmio);
    for (i = 0; i < ARRAY_SIZE(s->irq); i++) {
        sysbus_init_irq(SYS_BUS_DEVICE(s), &s->irq[i]);
    }

    for (i = 0; i < MT7981_ETH_NUM_PORTS; i++) {
        NetClientState *peer;

        memcpy(s->conf[i].macaddr.a, nic_mac[i], 6);
        s->conf[i].peers.queues = 1;
        peer = qemu_find_netdev(netdev_ids[i]);
        if (!peer) {
            continue;
        }
        s->conf[i].peers.ncs[0] = peer;
        s->nic[i] = qemu_new_nic(&net_mt7981_info, &s->conf[i],
                                 object_get_typename(OBJECT(dev)),
                                 netdev_ids[i], &dev->mem_reentrancy_guard, s);
        qemu_format_nic_info_str(qemu_get_queue(s->nic[i]),
                                 s->conf[i].macaddr.a);
    }
}

static void mt7981_eth_class_init(ObjectClass *oc, const void *data)
{
    DeviceClass *dc = DEVICE_CLASS(oc);

    dc->realize = mt7981_eth_realize;
    dc->desc = "MediaTek MT7981 Ethernet (MDIO/PHY, PCS, QDMA TX, PDMA RX)";
}

static const TypeInfo mt7981_eth_info = {
    .name = TYPE_MT7981_ETH,
    .parent = TYPE_SYS_BUS_DEVICE,
    .instance_size = sizeof(Mt7981EthState),
    .class_init = mt7981_eth_class_init,
};

static void mt7981_eth_register_types(void)
{
    type_register_static(&mt7981_eth_info);
}

type_init(mt7981_eth_register_types)
