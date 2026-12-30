    .text
    .globl CamScmSlow
    .p2align 2
CamScmSlow:
    stp x19, x20, [sp, #-48]!
    stp x29, x30, [sp, #16]
    str x18, [sp, #32]
    mov x19, x0
    mov x20, #64
    ldp x0, x1, [x19]
    ldp x2, x3, [x19, #16]
    ldp x4, x5, [x19, #32]
    ldp x6, x7, [x19, #48]
.LCamScmSlowResume:
    smc #0
    cmp w0, #1
    b.ne .LCamScmSlowDone
    subs x20, x20, #1
    b.eq .LCamScmSlowDone
    ldr x1, [x19, #8]
    ldp x2, x3, [x19, #16]
    ldp x4, x5, [x19, #32]
    ldr x7, [x19, #56]
    ldr x18, [sp, #32]
    b .LCamScmSlowResume
.LCamScmSlowDone:
    stp x0, x1, [x19]
    stp x2, x3, [x19, #16]
    stp x4, x5, [x19, #32]
    stp x6, x7, [x19, #48]
    ldr x18, [sp, #32]
    ldp x29, x30, [sp, #16]
    ldp x19, x20, [sp], #48
    ret
