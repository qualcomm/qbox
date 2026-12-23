.text
.globl boot_start
boot_start:
    // Give this thread HVX: SSR:XE (bit 31) enables the coprocessor and
    // SSR:XA (still 0) selects HVX context 0.  Without a context linked to
    // the CPU, the HVX instructions below raise an exception and the test
    // never gets to its final store.
    r1 = ssr
    r1 = setbit(r1, #31)
    ssr = r1
    isync

    // Load MMIO address from the constants section at the end of the binary
    r0 = memw(##mmio_addr)

    // Load and discard from MMIO_ADDR
    r2 = memw(r0)

    // v0 = vsplat(r3), with r3 = 0x0f0f0f0f, then vmem(r4+#0) = v0.  They
    // are encoded literally so that the firmware builds with any llvm-mc,
    // whether or not it was configured with the HVX features.
    r3 = #0x0f0f0f0f
    .word 0x19a3c020
    r4 = ##0x8000
    .word 0x2824c000

    // Read the last word of the vector back as a scalar.  It is 0x0f0f0f0f
    // only if the HVX instructions ran.
    r5 = memw(r4+#124)

    // Store the word to MMIO_ADDR
    memw(r0) = r5

end:
    // `wait(r0)` — encoded literally because some Hexagon versions of llvm-mc
    // don't accept the mnemonic; the bytes match the machine encoding.
    .word 0x6440c000
    jump end

.align 4
mmio_addr:
    .word 0
