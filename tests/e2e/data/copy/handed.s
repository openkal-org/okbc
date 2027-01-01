// A function that keeps no calling convention beneath which a copy of the program is begun: it calls
// what x9 names as often as x25 says and adds to x24 and v17 what comes of it, and goes on to
// another that does so once more. `through_others(f, a)` gives what the three leave.
.text
.p2align 2
.globl through_others
.type through_others, %function
through_others:
    .cfi_startproc
    stp x29, x30, [sp, #-48]!
    .cfi_def_cfa_offset 48
    .cfi_offset w29, -48
    .cfi_offset w30, -40
    stp x24, x25, [sp, #16]
    .cfi_offset w24, -32
    .cfi_offset w25, -24
    str x26, [sp, #32]
    .cfi_offset w26, -16
    mov x29, sp
    mov x26, x1
    mov x9, x0
    mov x24, x1
    mov x25, #2
    dup v17.2d, x1
    bl each_time
    umov x1, v17.d[1]
    mul x0, x24, x26
    add x0, x0, x1
    ldr x26, [sp, #32]
    ldp x24, x25, [sp, #16]
    ldp x29, x30, [sp], #48
    ret
    .cfi_endproc
.size through_others, .-through_others

.type each_time, %function
each_time:
    .cfi_startproc
    stp x30, x9, [sp, #-32]!
    .cfi_def_cfa_offset 32
    .cfi_offset w30, -32
1:  str q17, [sp, #16]
    mov x0, x25
    blr x9
    ldr q17, [sp, #16]
    ldr x9, [sp, #8]
    dup v16.2d, x0
    add v17.2d, v17.2d, v16.2d
    add x24, x24, x0
    subs x25, x25, #1
    b.ne 1b
    ldr x30, [sp], #32
    .cfi_def_cfa_offset 0
    .cfi_restore w30
    b once_more
    .cfi_endproc
.size each_time, .-each_time

.type once_more, %function
once_more:
    .cfi_startproc
    stp x30, x24, [sp, #-32]!
    .cfi_def_cfa_offset 32
    .cfi_offset w30, -32
    str q17, [sp, #16]
    cbz x24, 1f
    mov x0, #9
    blr x9
    add x24, x24, x0, lsl #4
1:  ldr q17, [sp, #16]
    ldr x30, [sp], #32
    .cfi_def_cfa_offset 0
    .cfi_restore w30
    ret
    .cfi_endproc
.size once_more, .-once_more
