.section .text.boot, "ax"
.global _start
_start:
    mrs x0, mpidr_el1
    and x0, x0, #0xff
    cbnz x0, secondary_park

    /* stack in upper SRAM (image is read at 0x100000..0x12a000) */
    ldr x0, =0x0013f000
    mov sp, x0
    bl bootrom_verify_main

halt:
    wfi
    b halt

secondary_park:
    wfi
    b secondary_park
