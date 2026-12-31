// Every shape in which an outliner leaves a run of instructions, each in a function of its own that
// keeps no calling convention, and `shapes(a, b)` that calls them and adds up what they leave.
.text
.p2align 2
.globl shapes
.type shapes, %function
shapes:
    .cfi_startproc
    stp x29, x30, [sp, #-64]!
    .cfi_def_cfa_offset 64
    .cfi_offset w29, -64
    .cfi_offset w30, -56
    stp x19, x20, [sp, #16]
    stp x21, x22, [sp, #32]
    .cfi_offset w19, -48
    .cfi_offset w20, -40
    .cfi_offset w21, -32
    .cfi_offset w22, -24
    mov x29, sp
    mov x20, x1
    mov x19, x0
    // A run that sets registers its caller goes on with.
    bl piece_sets
    add x21, x8, x19
    add x21, x21, x20
    add x21, x21, x9, lsl #4
    // One that leaves the flags of a comparison.
    mov x0, x19
    bl piece_compares
    cset x9, gt
    add x21, x21, x9, lsl #20
    // One that reads a register a call keeps.
    bl piece_reads
    add x21, x21, x0, lsl #2
    // One that ends in a call of another in its place.
    bl piece_tail
    add x21, x21, x0, lsl #3
    // One reached by a branch, with the end of its caller in it.
    mov x0, x21
    mov x1, x20
    bl with_epilogue
    mov x21, x0
    // One that calls others, the link register kept in a register by its caller.
    mov x9, x30
    bl piece_keeps
    mov x30, x9
    add x21, x21, x22
    // One that reads what lies on the stack where its caller put the link register aside.
    str x20, [sp, #48]
    str x30, [sp, #-16]!
    bl piece_stack
    ldr x30, [sp], #16
    add x21, x21, x10
    // One that calls a function and another such run, and keeps its own way back on the stack.
    bl piece_calls
    add x21, x21, x19
    add x21, x21, x22
    // One whose address is also taken: called as any function is, and as such a run.
    mov x0, x21
    bl piece_both
    add x21, x8, x0
    adr x9, piece_both
    mov x0, x21
    blr x9
    add x21, x21, x0
    // Ones that change the flags only, or a vector register.
    fmov d16, x21
    bl piece_vector
    fmov x9, d17
    add x21, x21, x9
    mov x0, x21
    ldp x21, x22, [sp, #32]
    ldp x19, x20, [sp, #16]
    ldp x29, x30, [sp], #64
    ret
    .cfi_endproc
.size shapes, .-shapes

.type piece_sets, %function
piece_sets:
    .cfi_startproc
    add x8, x19, x20
    mov x9, #5
    add x19, x20, #1
    mul x20, x20, x8
    ret
    .cfi_endproc
.size piece_sets, .-piece_sets

.type piece_compares, %function
piece_compares:
    .cfi_startproc
    cmp x0, x20
    ret
    .cfi_endproc
.size piece_compares, .-piece_compares

.type piece_reads, %function
piece_reads:
    .cfi_startproc
    eor x0, x19, x20
    ret
    .cfi_endproc
.size piece_reads, .-piece_reads

.type piece_tail, %function
piece_tail:
    .cfi_startproc
    mov x0, x19
    mov x1, x20
    b add_both
    .cfi_endproc
.size piece_tail, .-piece_tail

.type add_both, %function
add_both:
    .cfi_startproc
    add x0, x0, x1, lsl #1
    ret
    .cfi_endproc
.size add_both, .-add_both

.type with_epilogue, %function
with_epilogue:
    .cfi_startproc
    stp x29, x30, [sp, #-32]!
    .cfi_def_cfa_offset 32
    .cfi_offset w29, -32
    .cfi_offset w30, -24
    str x19, [sp, #16]
    .cfi_offset w19, -16
    mov x29, sp
    add x19, x1, #3
    add x0, x0, #1000
    b piece_epilogue
    .cfi_endproc
.size with_epilogue, .-with_epilogue

.type piece_epilogue, %function
piece_epilogue:
    .cfi_startproc
    add x0, x0, x19
    ldr x19, [sp, #16]
    ldp x29, x30, [sp], #32
    ret
    .cfi_endproc
.size piece_epilogue, .-piece_epilogue

.type piece_keeps, %function
piece_keeps:
    .cfi_startproc
    add x22, x21, #3
    ret
    .cfi_endproc
.size piece_keeps, .-piece_keeps

.type piece_stack, %function
piece_stack:
    .cfi_startproc
    ldr x10, [sp, #64]
    add x10, x10, #9
    ret
    .cfi_endproc
.size piece_stack, .-piece_stack

.type piece_calls, %function
piece_calls:
    .cfi_startproc
    str x30, [sp, #-16]!
    .cfi_def_cfa_offset 16
    .cfi_offset w30, -16
    mov x0, x19
    mov x1, x20
    bl add_both
    mov x19, x0
    bl piece_keeps
    ldr x30, [sp], #16
    .cfi_def_cfa_offset 0
    .cfi_restore w30
    ret
    .cfi_endproc
.size piece_calls, .-piece_calls

.type piece_both, %function
piece_both:
    .cfi_startproc
    add x8, x0, #7
    lsr x0, x8, #1
    ret
    .cfi_endproc
.size piece_both, .-piece_both

.type piece_vector, %function
piece_vector:
    .cfi_startproc
    add d17, d16, d16
    ret
    .cfi_endproc
.size piece_vector, .-piece_vector
