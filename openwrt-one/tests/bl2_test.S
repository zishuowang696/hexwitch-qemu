.section .text
.global _start
_start:
    ldr x0, =0x11002000
    adr x1, msg
1:
    ldrb w2, [x1], #1
    cbz w2, 2f
    str w2, [x0]
    b 1b
2:
    wfi
    b 2b
msg:
    .asciz "\nBL2(raw flash offset 0): hello from OpenWrt One virtual platform!\n"
