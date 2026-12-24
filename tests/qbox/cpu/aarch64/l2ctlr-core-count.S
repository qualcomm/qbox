.text
.global _start

_start:
    adr x1, mmio_addr
    ldr x1, [x1]                // x1 = MMIO_ADDR

    mrs x0, mpidr_el1
    and x0, x0, #0xff
    lsl x0, x0, #3
    add x1, x1, x0

    mrs x3, s3_1_c11_c0_2       // L2CTLR_EL1
    ubfx x3, x3, #24, #2
    str x3, [x1]

end:
    wfi
    b end

.align 3
mmio_addr:
    .quad 0
