#ifndef HW_ARM_RASPI5_BOOT_H
#define HW_ARM_RASPI5_BOOT_H

#include "hw/core/boards.h"
#include "system/blockdev.h"

bool raspi5_boot_from_sd(MachineState *ms, BlockBackend *blk);
const unsigned char *raspi5_qemu_dtb(size_t *len);

#endif
