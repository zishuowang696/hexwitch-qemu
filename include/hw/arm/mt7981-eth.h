/*
 * MediaTek MT7981 Ethernet: MDIO/PHY, SGMII PCS and QDMA/PDMA data path
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef HW_ARM_MT7981_ETH_H
#define HW_ARM_MT7981_ETH_H

#include "hw/core/sysbus.h"
#include "hw/core/qdev.h"
#include "hw/core/irq.h"
#include "net/net.h"
#include "qom/object.h"

#define TYPE_MT7981_ETH "mt7981-eth"
OBJECT_DECLARE_SIMPLE_TYPE(Mt7981EthState, MT7981_ETH)

#define MT7981_ETH_NUM_PORTS 2
#define MT7981_ETH_FE_SIZE   0x80000
#define MT7981_ETH_TX_FRAME_MAX 65536

struct Mt7981EthState {
    SysBusDevice parent_obj;
    MemoryRegion fe_mmio;
    MemoryRegion sram;
    MemoryRegion pcs0_mmio;
    MemoryRegion pcs1_mmio;
    uint32_t *fe_regs;
    uint32_t pcs0_regs[0x1000 / 4];
    uint32_t pcs1_regs[0x1000 / 4];
    uint32_t mdio_iac;
    uint16_t phy_regs[32][32];
    uint16_t mdio_c45_reg;
    uint8_t mmd_dev[32];
    uint16_t mmd_reg[32];
    uint16_t mmd_ctrl[32];

    qemu_irq irq[4];

    NICState *nic[MT7981_ETH_NUM_PORTS];
    NICConf conf[MT7981_ETH_NUM_PORTS];

    /* QDMA TX ring state (MT7986 register map, used by MT7981). */
    uint32_t tx_ring_base;
    uint32_t tx_ring_size;
    uint32_t tx_dtx_ptr;
    uint32_t tx_ctx_ptr;
    uint32_t tx_crx_ptr;
    uint32_t tx_drx_ptr;
    uint32_t tx_sw_head;
    uint32_t tx_irq_status;
    uint32_t tx_irq_mask;
    bool tx_dma_enabled;

    uint8_t tx_frame[MT7981_ETH_TX_FRAME_MAX + 64];
    size_t tx_frame_len;
    int tx_frame_mac;
    bool tx_frame_csum;
    bool tx_frame_tso;
    bool tx_frame_vlan;
    uint16_t tx_frame_vlan_tci;

    /* PDMA RX ring state. */
    uint32_t rx_ring_base;
    uint32_t rx_ring_size;
    uint32_t rx_sw_idx;
    uint32_t rx_cpu_idx;
    uint32_t rx_irq_status;
    uint32_t rx_irq_mask;
    bool rx_dma_enabled;

    uint64_t tx_packets;
    uint64_t rx_packets;
    uint64_t tx_dropped;
    uint64_t rx_dropped;
};

#endif
