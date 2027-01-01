// A function that keeps no calling convention, beneath which a copy of the program may begin, and
// that goes on to one a register names: who returns for it in the copy does not know what to give
// back.
.text
.p2align 2
.globl calls_gone
.type calls_gone, %function
calls_gone:
    .cfi_startproc
    stp x29, x30, [sp, #-32]!
    .cfi_def_cfa_offset 32
    .cfi_offset w29, -32
    .cfi_offset w30, -24
    str x19, [sp, #16]
    .cfi_offset w19, -16
    mov x19, #3
    adr x16, 1f
    bl gone
1:
    mov x0, x19
    ldr x19, [sp, #16]
    ldp x29, x30, [sp], #32
    ret
    .cfi_endproc
.size calls_gone, .-calls_gone

.type gone, %function
gone:
    .cfi_startproc
    sub x19, x19, #1
    cbnz x19, gone
    br x16
    .cfi_endproc
.size gone, .-gone

// What makes the image one that can begin a copy of itself.
.globl copies
.type copies, %function
copies:
    .cfi_startproc
    b kal_space_start
    .cfi_endproc
.size copies, .-copies
