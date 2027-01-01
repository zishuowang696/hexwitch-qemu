.section .text
.global _start
_start:
    /* hold secondary CPUs (MPIDR_EL1.Aff0 != 0) */
    mrs x0, mpidr_el1
    and x0, x0, #0xff
    cbnz x0, secondary_park

    /* print banner over UART0 (0x11002000) */
    ldr x0, =0x11002000
    adr x1, msg
1:
    ldrb w2, [x1], #1
    cbz w2, 2f
    str w2, [x0]
    b 1b
2:
    /*
     * MTK NFI/SNFI read path: SNF_MAC READ_TO_CACHE + NFI custom DMA read.
     * NFI base: 0x11005000. Use 2 KiB+64 B raw page layout, scratch in SRAM.
     */
    ldr x5, =0x11005000      /* NFI/SNFI registers */
    ldr x6, =0x00100000      /* SRAM destination */
    ldr x15, =0x00130000     /* 2112 B raw page scratch in SRAM */
    mov x7, #0               /* page index */
    mov x8, #84              /* 84 pages * 2048 = 172 KiB */
page_loop:
    /* SNF_MAC op: READ_TO_CACHE (0x13) + 3-byte big-endian page number */
    mov w9, #0x13
    strb w9, [x5, #0x800]
    lsr w9, w7, #16
    and w9, w9, #0xff
    strb w9, [x5, #0x801]
    lsr w9, w7, #8
    and w9, w9, #0xff
    strb w9, [x5, #0x802]
    and w9, w7, #0xff
    strb w9, [x5, #0x803]

    mov w9, #4
    str w9, [x5, #0x504]     /* SNF_MAC_OUTL = 4 */
    str wzr, [x5, #0x508]    /* SNF_MAC_INL = 0 */
    mov w9, #0x0c            /* SF_MAC_EN | SF_TRIG */
    str w9, [x5, #0x500]
wait_mac:
    ldr w9, [x5, #0x500]     /* WIP_READY (bit1) */
    tbz w9, #1, wait_mac
wait_wip:
    ldr w9, [x5, #0x500]     /* WIP (bit0) clear */
    tbnz w9, #0, wait_wip

    /* NFI custom read configured for raw 2K+64B page DMA to scratch */
    mov w9, #0x2000          /* NFI_CON: 2 sectors << 12 */
    str w9, [x5, #0x008]
    mov w9, #0x6007          /* CUST|DMA_BURST|READ_MODE|DMA_MODE */
    strh w9, [x5, #0x000]    /* NFI_CNFG */
    str w15, [x5, #0x080]    /* NFI_STRADDR */
    ldr w9, =0x80000100      /* NFI_INTR_EN: INTR_EN | CUS_READ */
    str w9, [x5, #0x010]
    strh wzr, [x5, #0x020]   /* NFI_CMD = DUMMY_READ (0) */
    ldr w9, [x5, #0x008]
    orr w9, w9, #0x100       /* CON_BRD */
    str w9, [x5, #0x008]
    mov w9, #1
    strh w9, [x5, #0x040]    /* NFI_STRDATA = STR_DATA */
wait_read:
    ldr w9, [x5, #0x550]     /* SNF_STA_CTL1 */
    tbz w9, #27, wait_read   /* CUS_READ_DONE */
    tbnz w9, #29, ecc_error  /* simplified ECC/DMA error */

    /* clear SNF done/error, interrupt, and disable NFI */
    mov w10, #(1 << 27)
    orr w10, w10, #(1 << 29)
    str w10, [x5, #0x550]
    mov w9, #0x100           /* CUS_READ interrupt */
    str w9, [x5, #0x014]     /* NFI_INTR_STA W1C */
    str wzr, [x5, #0x010]
    str wzr, [x5, #0x008]
    strh wzr, [x5, #0x000]

    /* page 0: OOB[0] is raw page buffer offset 2048; 0xFF good */
    cbnz x7, skip_bb
    ldrb w9, [x15, #2048]
    cmp w9, #0xff
    b.ne bad_block
skip_bb:

    /* copy 2048B page data from scratch to SRAM destination */
    mov x10, #2048
copy_loop:
    ldrb w9, [x15], #1
    strb w9, [x6], #1
    subs x10, x10, #1
    b.ne copy_loop
    ldr x15, =0x00130000
    add x7, x7, #1
    subs x8, x8, #1
    b.ne page_loop

    /* Check magic "SPINAND!" (little-endian words) at 0x00100000 */
    ldr x11, =0x00100000
    ldr w9, [x11]
    ldr w10, =0x4e495053       /* "SPIN" */
    cmp w9, w10
    b.ne simple_bl2
    ldr w9, [x11, #4]
    ldr w10, =0x21444e41       /* "AND!" */
    cmp w9, w10
    b.ne simple_bl2

    /* Real MTK preloader: payload starts at header+0xb00; copy to L2 SRAM 0x201000 */
    add x12, x11, #0xb00
    ldr x13, =0x00201000
    ldr x14, =0x28800          /* preloader payload rounded up */
copy_payload:
    ldrb w9, [x12], #1
    strb w9, [x13], #1
    subs x14, x14, #1
    b.ne copy_payload
    ldr x4, =0x00201000
    br x4

simple_bl2:
    ldr x4, =0x00100000
    br x4

ecc_error:
    ldr x0, =0x11002000
    adr x1, msg_ecc
    b print_exit
bad_block:
    ldr x0, =0x11002000
    adr x1, msg_bad
print_exit:
    ldrb w2, [x1], #1
    cbz w2, halt
    str w2, [x0]
    b print_exit
halt:
    wfi
    b halt
secondary_park:
    wfi
    b secondary_park

msg:
    .asciz "BootROM: SPI-NAND page read 84x2048B -> SRAM@0x00100000\n"
msg_bad:
    .asciz "BootROM: BAD BLOCK marker on page 0, abort\n"
msg_ecc:
    .asciz "BootROM: ECC ERROR on NAND page read, abort\n"
