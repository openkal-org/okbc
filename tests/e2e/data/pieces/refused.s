// Two functions that keep no calling convention and cannot be put into their callers: one with a
// loop of its own, one that comes back to itself by way of another.
.text
.p2align 2
.globl calls_looping
.type calls_looping, %function
calls_looping:
    .cfi_startproc
    stp x29, x30, [sp, #-32]!
    .cfi_def_cfa_offset 32
    .cfi_offset w29, -32
    .cfi_offset w30, -24
    str x19, [sp, #16]
    .cfi_offset w19, -16
    mov x19, #3
    bl looping
    mov x0, x19
    ldr x19, [sp, #16]
    ldp x29, x30, [sp], #32
    ret
    .cfi_endproc
.size calls_looping, .-calls_looping

.type looping, %function
looping:
    .cfi_startproc
    sub x19, x19, #1
    cbnz x19, looping
    ret
    .cfi_endproc
.size looping, .-looping

.p2align 2
.globl calls_itself_through
.type calls_itself_through, %function
calls_itself_through:
    .cfi_startproc
    stp x29, x30, [sp, #-32]!
    .cfi_def_cfa_offset 32
    .cfi_offset w29, -32
    .cfi_offset w30, -24
    str x19, [sp, #16]
    .cfi_offset w19, -16
    bl again
    mov x0, x19
    ldr x19, [sp, #16]
    ldp x29, x30, [sp], #32
    ret
    .cfi_endproc
.size calls_itself_through, .-calls_itself_through

.type again, %function
again:
    .cfi_startproc
    str x30, [sp, #-16]!
    .cfi_def_cfa_offset 16
    .cfi_offset w30, -16
    add x19, x19, #1
    bl deeper
    ldr x30, [sp], #16
    ret
    .cfi_endproc
.size again, .-again

.type deeper, %function
deeper:
    .cfi_startproc
    cmp x19, #10
    b.hs 1f
    str x30, [sp, #-16]!
    .cfi_def_cfa_offset 16
    .cfi_offset w30, -16
    bl again
    ldr x30, [sp], #16
    .cfi_def_cfa_offset 0
    .cfi_restore w30
1:  ret
    .cfi_endproc
.size deeper, .-deeper
