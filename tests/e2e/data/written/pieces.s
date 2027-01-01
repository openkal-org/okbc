// What the program writes as code: kept among its data, and copied to where it is run. The places
// the program fills are 8 bytes each, behind the instructions.
    .macro piece name
    .p2align 3
    .global \name, \name\()_end
\name:
    .endm
    .section .rodata

    piece sums                      // x0 + x1, then the numbers from 1 to that
    add x1, x0, x1
    mov x0, #0
1:  add x0, x0, x1
    subs x1, x1, #1
    b.ne 1b
    ret
sums_end:

    piece halves                    // d0 and a number: the one by its half
    scvtf d1, x0
    fmov d2, #0.5
    fmul d1, d1, d2
    fmul d0, d0, d1
    ret
halves_end:

    piece calls                     // one of its own, and one of the program's by its address
    stp x29, x30, [sp, #-32]!
    mov x29, sp
    str x19, [sp, #16]
    mov x19, x0
    bl 2f
    ldr x16, 3f
    blr x16
    add x0, x0, x19
    ldr x19, [sp, #16]
    ldp x29, x30, [sp], #32
    ret
2:  add x0, x0, x0, lsl #1
    ret
    .p2align 3
3:  .quad 0                         // the function
calls_end:

    piece gives                     // to a function that reads x17, as libffi's callbacks go
    ldr x16, 4f
    adr x17, . - 4
    br x16
    .p2align 3
4:  .quad 0                         // the function
    .quad 0                         // what it finds beside
gives_end:

    piece goes_on                   // to a place of its own that only the program knows
    stp x19, x20, [sp, #-16]!
    mov x19, x0
    fmov d9, x0
    mov x20, #7
    br x1
    brk #1
    .global goes_on_there
goes_on_there:
    fmov x1, d9
    add x0, x19, x20
    add x0, x0, x1
    ldp x19, x20, [sp], #16
    ret
goes_on_end:

    piece turns                     // as often as x0 says, through a register at each turn
    mov x2, #0
    adr x3, 6f
    adr x4, 5f
6:  add x2, x2, x0
    subs x0, x0, #1
    csel x5, x3, x4, ne
    br x5
5:  mov x0, x2
    ret
turns_end:

    piece parts                     // that keep nothing for each other, and go back by any register
    mov x9, x30
    mov x10, #3
    mov x11, #0
10: bl 11f
    subs x10, x10, #1
    b.ne 10b
    mov x0, x11
    br x9
11: mov x12, x30
    mul x13, x10, x0
    bl 12f
    br x12
12: add x11, x11, x13
    ret
parts_end:

    piece passes                    // on to a function of the program, and one more
    stp x29, x30, [sp, #-16]!
    mov x29, sp
    ldr x16, 9f
    blr x16
    add x0, x0, #1
    ldp x29, x30, [sp], #16
    ret
    .p2align 3
9:  .quad 0                         // the function
passes_end:

    piece hands                     // the same by way of a place whose address the program put there,
    stp x29, x30, [sp, #-32]!       // which takes vectors that no call hands over
    mov x29, sp
    dup v9.2d, x0
    dup v20.2d, x0
    dup v31.2d, x0
    mov x0, #-1
    ldr x16, 8f
    br x16
    brk #1
    .global hands_there
hands_there:
    umov x0, v9.d[0]
    add v20.2d, v20.2d, v31.2d      // three times the levels: more than that is left of it
    add v20.2d, v20.2d, v9.2d
    addp d20, v20.2d
    str d20, [sp, #16]
    add x1, x0, x0, lsl #1
    lsl x1, x1, #1
    str x1, [sp, #24]
    ldr x16, 9f
    blr x16
    ldp x1, x2, [sp, #16]
    sub x1, x1, x2
    add x0, x0, x1
    add x0, x0, #1
    ldp x29, x30, [sp], #32
    ret
    .p2align 3
9:  .quad 0                         // the function
8:  .quad 0                         // the place
hands_end:

    piece answers                   // what the program puts there
    mov w0, #0
    ret
answers_end:

    // Of the program itself: what `gives` goes to, which reads what lies beside that as the entry of
    // libffi's callbacks does. x17 is where `gives` lies; x0 is an argument.
    .text
    .global receives
    .type receives, %function
receives:                           // one run, which makes the frame and goes on into the next
    .cfi_startproc
    hint #34                        // BTI c
    stp x29, x30, [sp, #-32]!
    str q0, [sp, #16]
    b goes_with_frame
    .cfi_endproc
    .size receives, . - receives
    nop
    .type goes_with_frame, %function
goes_with_frame:
    .cfi_startproc
    .cfi_def_cfa_offset 32
    .cfi_offset x29, -32
    .cfi_offset x30, -24
    mov x29, sp
    ldr x1, [x17, #24]
    cbz x0, 7f
    add x0, x0, #1
7:  bl received
    ldp x29, x30, [sp], #32
    ret
    .cfi_endproc
    .size goes_with_frame, . - goes_with_frame
    .section .note.GNU-stack, "", %progbits
