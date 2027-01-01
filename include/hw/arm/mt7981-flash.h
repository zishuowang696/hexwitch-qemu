/*
 * MT7981 SPI-NAND and SPI-NOR flash chip models
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#ifndef HW_ARM_MT7981_FLASH_H
#define HW_ARM_MT7981_FLASH_H

#include <stdint.h>
#include "hw/core/qdev.h"
#include "qom/object.h"
#include "system/blockdev.h"

#define MT7981_NAND_PAGE            2048u
#define MT7981_NAND_OOB             64u
#define MT7981_NAND_STRIDE          (MT7981_NAND_PAGE + MT7981_NAND_OOB)
#define MT7981_NAND_PAGES_PER_BLOCK 64u
#define MT7981_NAND_BLOCKS          1024u
/* Match the ID reported to the guest: 1024 blocks x 64 pages x 2112 bytes. */
#define MT7981_NAND_SIZE            (MT7981_NAND_BLOCKS * MT7981_NAND_PAGES_PER_BLOCK * MT7981_NAND_STRIDE)
#define MT7981_NOR_SIZE             (16u * 1024u * 1024u)

#define TYPE_MT7981_NAND "mt7981-nand"
OBJECT_DECLARE_SIMPLE_TYPE(Mt7981NandState, MT7981_NAND)

struct Mt7981NandState {
    DeviceState parent_obj;
    BlockBackend *blk;
    uint8_t *storage;
    uint32_t size;
    uint64_t backing_size;
    bool backing_data_only;
};

typedef Mt7981NandState Mt7981Nand;

typedef struct Mt7981Nor {
    uint8_t *storage;
    uint32_t size;
    uint8_t status;
} Mt7981Nor;

Mt7981Nor *mt7981_nor_new(void);
void mt7981_nor_free(Mt7981Nor *nor);

int mt7981_nand_write(Mt7981Nand *nand, uint64_t off, const void *buf, size_t len);
int mt7981_nand_erase(Mt7981Nand *nand, uint64_t off, size_t len);

#endif
