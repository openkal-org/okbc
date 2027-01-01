// Functions that keep no calling convention and cannot be put into their callers, for they have ways
// of their own: with loops, called by others of the kind, gone on to, run on into with a frame that
// the next takes down, and one that comes back to itself by way of another. `handed(a, b)` calls
// them and adds up what they leave.
.text
.p2align 2
.globl handed
.type handed, %function
handed:
    .cfi_startproc
    stp x29, x30, [sp, #-112]!
    .cfi_def_cfa_offset 112
    .cfi_offset w29, -112
    .cfi_offset w30, -104
    stp x19, x20, [sp, #16]
    .cfi_offset w19, -96
    .cfi_offset w20, -88
    stp x21, x22, [sp, #32]
    .cfi_offset w21, -80
    .cfi_offset w22, -72
    stp x23, x24, [sp, #48]
    .cfi_offset w23, -64
    .cfi_offset w24, -56
    stp d8, d9, [sp, #64]
    .cfi_offset b8, -48
    .cfi_offset b9, -40
    mov x29, sp
    mov x21, x0
    mov x22, x1
    // Registers no call passes, whole vectors and the flags, both ways.
    add x9, x21, #2
    mov x10, x22
    mov x23, x21
    dup v9.2d, x21
    dup v20.2d, x22
    cmp x22, x21
    bl turns
    cset x12, hi
    add x21, x21, x10
    add x21, x21, x23, lsl #1
    add x21, x21, x11, lsl #20
    add x21, x21, x12, lsl #21
    umov x12, v17.d[1]
    add x21, x21, x12
    // One that calls it, and a function that keeps the convention in between.
    mov x9, #3
    mov x24, #2
    bl turns_again
    add x21, x21, x10
    eor x21, x21, x23
    add x21, x21, x24
    // Ones that go on to another, on either way.
    mov x24, #0
    mov x9, #4
    bl goes_on
    add x21, x21, x10
    mov x24, #2
    mov x9, #1
    bl goes_on
    add x21, x21, x23
    // One that runs on into the next, whose frame that one takes down.
    mov x24, #5
    bl runs_on
    add x21, x21, x10
    mov x24, #6
    bl goes_into
    add x21, x21, x10
    // And the same by the frame pointer, as written by hand, entered from two beginnings.
    mov x0, #3
    bl begins_framed
    add x21, x21, x0
    mov x0, #4
    bl begins_otherwise
    add x21, x21, x0
    bl calls_looping
    add x21, x21, x0
    bl calls_itself_through
    add x0, x21, x0
    ldp d8, d9, [sp, #64]
    ldp x23, x24, [sp, #48]
    ldp x21, x22, [sp, #32]
    ldp x19, x20, [sp, #16]
    ldp x29, x30, [sp], #112
    ret
    .cfi_endproc
.size handed, .-handed

.type turns, %function
turns:
    .cfi_startproc
    cset x11, cs
1:  add x10, x10, x9, lsl #1
    eor x23, x23, x10
    add v9.2d, v9.2d, v20.2d
    subs x9, x9, #1
    b.ne 1b
    mov v17.16b, v9.16b
    cmp x10, x23
    ret
    .cfi_endproc
.size turns, .-turns

.type turns_again, %function
turns_again:
    .cfi_startproc
    str x30, [sp, #-16]!
    .cfi_def_cfa_offset 16
    .cfi_offset w30, -16
1:  bl turns
    add x9, x24, #3
    stp x9, x10, [sp, #-16]!
    .cfi_def_cfa_offset 32
    mov x0, x10
    bl plain
    ldp x9, x10, [sp], #16
    .cfi_def_cfa_offset 16
    add x10, x10, x0
    subs x24, x24, #1
    b.ne 1b
    ldr x30, [sp], #16
    .cfi_def_cfa_offset 0
    .cfi_restore w30
    ret
    .cfi_endproc
.size turns_again, .-turns_again

.type plain, %function
plain:
    .cfi_startproc
    add x0, x0, #7
    mov x9, #0
    mov x10, #0
    movi v20.2d, #0
    ret
    .cfi_endproc
.size plain, .-plain

.type goes_on, %function
goes_on:
    .cfi_startproc
    add x10, x10, #1
    cbz x24, turns
    b turns_again
    .cfi_endproc
.size goes_on, .-goes_on

.type runs_on, %function
runs_on:
    .cfi_startproc
    stp x19, x20, [sp, #-16]!
    .cfi_def_cfa_offset 16
    .cfi_offset w19, -16
    .cfi_offset w20, -8
    mov x19, x24
    cbz x19, 1f
    add x10, x10, #3
1:
    .cfi_endproc
.size runs_on, .-runs_on
.type behind, %function
behind:
    .cfi_startproc
    .cfi_def_cfa_offset 16
    .cfi_offset w19, -16
    .cfi_offset w20, -8
1:  add x10, x10, x19
    subs x19, x19, #1
    b.ne 1b
    ldp x19, x20, [sp], #16
    .cfi_def_cfa_offset 0
    ret
    .cfi_endproc
.size behind, .-behind
.type goes_into, %function
goes_into:
    .cfi_startproc
    stp x19, x20, [sp, #-16]!
    .cfi_def_cfa_offset 16
    .cfi_offset w19, -16
    .cfi_offset w20, -8
    lsl x19, x24, #1
    b behind
    .cfi_endproc
.size goes_into, .-goes_into

.type begins_framed, %function
begins_framed:
    .cfi_startproc
    stp x29, x30, [sp, #-32]!
    .cfi_def_cfa_offset 32
    .cfi_offset w29, -32
    .cfi_offset w30, -24
    mov x29, sp
    stp x19, x20, [sp, #16]
    .cfi_offset w19, -16
    .cfi_offset w20, -8
    sub sp, sp, #32
    mov x19, #2
    mov x20, x0
    .cfi_endproc
.size begins_framed, .-begins_framed
.type framed, %function
framed:
    .cfi_startproc
    .cfi_def_cfa w29, 32
    .cfi_offset w29, -32
    .cfi_offset w30, -24
    .cfi_offset w19, -16
    .cfi_offset w20, -8
1:  add x0, x0, x20, lsl #1
    str x0, [sp, #8]
    subs x19, x19, #1
    b.ne 1b
    ldr x0, [sp, #8]
    ldp x19, x20, [x29, #16]
    add sp, sp, #32
    ldp x29, x30, [sp], #32
    .cfi_def_cfa wsp, 0
    ret
    .cfi_endproc
.size framed, .-framed
.type begins_otherwise, %function
begins_otherwise:
    .cfi_startproc
    stp x29, x30, [sp, #-32]!
    .cfi_def_cfa_offset 32
    .cfi_offset w29, -32
    .cfi_offset w30, -24
    mov x29, sp
    stp x19, x20, [sp, #16]
    .cfi_offset w19, -16
    .cfi_offset w20, -8
    sub sp, sp, #32
    mov x19, #5
    mov x20, #7
    cbnz x0, framed
    b framed
    .cfi_endproc
.size begins_otherwise, .-begins_otherwise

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
    mov x19, #1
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
