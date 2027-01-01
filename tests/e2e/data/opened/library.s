// A reader of steps as GCC writes one: the table's address is kept in a register for all of them,
// which one case uses for something else before it calls `abort`. That does not come back, and
// what stands behind the call is another case, with the table's address where it was.
.text
.p2align 2
.globl steps
.type steps, %function
steps:  // (the steps, a byte each; a value)
    .cfi_startproc
    stp x29, x30, [sp, #-48]!
    .cfi_def_cfa_offset 48
    .cfi_offset 29, -48
    .cfi_offset 30, -40
    stp x19, x20, [sp, #16]
    .cfi_offset 19, -32
    .cfi_offset 20, -24
    str x21, [sp, #32]
    .cfi_offset 21, -16
    mov x29, sp
    mov x19, x0
    mov x20, x1
    adrp x21, 6f
    add x21, x21, :lo12:6f
1:  ldrb w0, [x19], #1
    cmp w0, #3
    b.hi 4f
    ldrh w0, [x21, w0, uxtw #1]
    adr x1, 2f
    add x0, x1, w0, sxth #2
    br x0
2:  add x20, x20, #5
    b 1b
3:  lsl x20, x20, #1
    b 1b
4:  mov x21, x19
    bl abort
5:  sub x20, x20, #1
    b 1b
7:  mov x0, x20
    ldr x21, [sp, #32]
    ldp x19, x20, [sp, #16]
    ldp x29, x30, [sp], #48
    ret
    .cfi_endproc
.size steps, .-steps
.section .rodata
.p2align 1
6:  .hword (2b - 2b) / 4, (3b - 2b) / 4, (5b - 2b) / 4, (7b - 2b) / 4

.section .note.GNU-stack,"",@progbits
