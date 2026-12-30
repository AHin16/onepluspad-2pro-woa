    .text
    .globl CamCpuTranslate
    .p2align 2
CamCpuTranslate:
    mrs x2, daif
    msr daifset, #2
    mrs x1, par_el1
    at s1e1r, x0
    isb
    mrs x0, par_el1
    msr par_el1, x1
    msr daif, x2
    ret

    .globl CamDmaInvalidate
    .p2align 2
CamDmaInvalidate:
    dsb sy
    mrs x8, ctr_el0
    ubfx x8, x8, #16, #4
    mov x9, #4
    lsl x8, x9, x8
.LDmaRow:
    add x5, x0, x1
    add x6, x0, x4
.LDmaBlock:
    add x7, x6, #256
    mov x9, x6
.LDmaLine:
    dc ivac, x9
    add x9, x9, x8
    cmp x9, x7
    b.lo .LDmaLine
    add x6, x6, #512
    cmp x6, x5
    b.lo .LDmaBlock
    add x0, x0, x2
    subs w3, w3, #1
    b.ne .LDmaRow
    dsb sy
    ret
