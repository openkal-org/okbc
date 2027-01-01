// What lies behind a call that its caller knew not to come back, and the stack looked at a page at a
// time by a run that is called for it.
.text
.p2align 2

// A function that calls one that does not come back, with a frame of its own, at its end: behind the
// call lies another way of it, which has no frame. `unreached(a)` is 4 a + 1, and is not asked for
// 0, which would go there.
.type picks, %function
picks:
    .cfi_startproc
    cbz x0, .Lnever
    add x0, x0, x0, lsl #1
    b .Lbehind
.Lnever:
    stp x29, x30, [sp, #-16]!
    mov x29, sp
    adrp x0, why
    add x0, x0, :lo12:why
    bl ends
.Lbehind:
    add x0, x0, #1
    ret
    .cfi_endproc
.size picks, .-picks

.globl unreached
.type unreached, %function
unreached:
    .cfi_startproc
    stp x29, x30, [sp, #-32]!
    .cfi_def_cfa_offset 32
    .cfi_offset w29, -32
    .cfi_offset w30, -24
    str x19, [sp, #16]
    .cfi_offset w19, -16
    mov x29, sp
    mov x19, x0
    bl picks
    add x0, x0, x19
    ldr x19, [sp, #16]
    ldp x29, x30, [sp], #32
    ret
    .cfi_endproc
.size unreached, .-unreached

// A frame of 12 KiB, made a page at a time by a run that moves the stack pointer and compares it.
.type a_page, %function
a_page:
    .cfi_startproc
    sub sp, sp, #1, lsl #12
    str xzr, [sp]
    cmp sp, x9
    ret
    .cfi_endproc
.size a_page, .-a_page

.type large, %function
large:
    .cfi_startproc
    stp x29, x30, [sp, #-32]!
    stp x19, x20, [sp, #16]
    mov x29, sp
    sub x9, sp, #3, lsl #12
1:  bl a_page
    b.ne 1b
    mov x19, x0
    str x19, [sp, #4000]
    lsl x20, x0, #2
    ldr x0, [sp, #4000]
    add x0, x0, x20
    add sp, sp, #3, lsl #12
    ldp x19, x20, [sp, #16]
    ldp x29, x30, [sp], #32
    ret
    .cfi_endproc
.size large, .-large

// `outlined(a)` is 6 a: its own register is kept by what it calls.
.globl outlined
.type outlined, %function
outlined:
    .cfi_startproc
    stp x29, x30, [sp, #-32]!
    .cfi_def_cfa_offset 32
    .cfi_offset w29, -32
    .cfi_offset w30, -24
    str x19, [sp, #16]
    .cfi_offset w19, -16
    mov x29, sp
    mov x19, x0
    bl large
    add x0, x0, x19
    ldr x19, [sp, #16]
    ldp x29, x30, [sp], #32
    ret
    .cfi_endproc
.size outlined, .-outlined

.section .rodata
why:
    .asciz "!"
