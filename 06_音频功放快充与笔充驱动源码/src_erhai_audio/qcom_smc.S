.text
.global QcomSmc
.align 4
QcomSmc:
    stp x19, x20, [sp, #-32]!
    stp x29, x30, [sp, #16]
    mov x19, x0
    ldp x0, x1, [x19, #0]
    ldp x2, x3, [x19, #16]
    ldp x4, x5, [x19, #32]
    ldp x6, x7, [x19, #48]
    smc #0
    mrs x18, tpidr_el1
    and x18, x18, #0xfffffffffffff000
    stp x0, x1, [x19, #0]
    stp x2, x3, [x19, #16]
    stp x4, x5, [x19, #32]
    stp x6, x7, [x19, #48]
    ldp x29, x30, [sp, #16]
    ldp x19, x20, [sp], #32
    ret
