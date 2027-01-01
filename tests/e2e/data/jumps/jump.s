// setjmp and longjmp of the usual shape: what is saved is read back through x0, and the way back is `br x30`.
.text
.p2align 2
.globl my_setjmp
.type my_setjmp, %function
my_setjmp:
    .cfi_startproc
    stp x19, x20, [x0, #0]
    stp x21, x22, [x0, #16]
    stp x23, x24, [x0, #32]
    stp x25, x26, [x0, #48]
    stp x27, x28, [x0, #64]
    stp x29, x30, [x0, #80]
    mov x2, sp
    str x2, [x0, #104]
    stp d8, d9, [x0, #112]
    stp d10, d11, [x0, #128]
    stp d12, d13, [x0, #144]
    stp d14, d15, [x0, #160]
    mov x0, #0
    ret
    .cfi_endproc
.size my_setjmp, .-my_setjmp
.globl my_longjmp
.type my_longjmp, %function
my_longjmp:
    .cfi_startproc
    ldp x19, x20, [x0, #0]
    ldp x21, x22, [x0, #16]
    ldp x23, x24, [x0, #32]
    ldp x25, x26, [x0, #48]
    ldp x27, x28, [x0, #64]
    ldp x29, x30, [x0, #80]
    ldr x2, [x0, #104]
    mov sp, x2
    ldp d8, d9, [x0, #112]
    ldp d10, d11, [x0, #128]
    ldp d12, d13, [x0, #144]
    ldp d14, d15, [x0, #160]
    cmp w1, #0
    csinc w0, w1, wzr, ne
    br x30
    .cfi_endproc
.size my_longjmp, .-my_longjmp

// The way out of an unwinder as GCC writes it (`__builtin_eh_return`): the stack pointer is moved by
// what a register says, and by nothing where the function returns: (buffer, value, whether it goes).
.macro back_as_it_was
    ldr x5, [x0, #104]
    mov x6, sp
    sub x5, x5, x6
    ldp x19, x20, [x0, #0]
    ldp x21, x22, [x0, #16]
    ldp x23, x24, [x0, #32]
    ldp x25, x26, [x0, #48]
    ldp x27, x28, [x0, #64]
    ldp d8, d9, [x0, #112]
    ldp d10, d11, [x0, #128]
    ldp d12, d13, [x0, #144]
    ldp d14, d15, [x0, #160]
    ldp x29, x6, [x0, #80]
.endm
.globl my_unwound
.type my_unwound, %function
my_unwound:
    .cfi_startproc
    mov x4, x2
    cbz x2, 1f
    back_as_it_was
1:  mov x0, x1
    cbz x4, 2f
    add sp, sp, x5
    br x6
2:  ret
    .cfi_endproc
.size my_unwound, .-my_unwound
// And as it did before: the same instructions go and return.
.globl my_unwound_before
.type my_unwound_before, %function
my_unwound_before:
    .cfi_startproc
    mov x5, x2
    cbz x2, 1f
    back_as_it_was
    mov x30, x6
1:  mov x0, x1
    add sp, sp, x5
    ret
    .cfi_endproc
.size my_unwound_before, .-my_unwound_before

// A switch upon cases below 0, as GCC writes it: the index is what the addition leaves where it
// carries, and the flag it sets bounds it.
.globl below
.type below, %function
below:
    .cfi_startproc
    adds w2, w0, #3
    b.lo 5f
    adrp x1, below_table
    add x1, x1, :lo12:below_table
    ldrb w1, [x1, w2, uxtw]
    adr x2, 2f
    add x1, x2, w1, sxtb #2
    br x1
2:  mov x0, #30
    ret
3:  mov x0, #20
    ret
4:  mov x0, #10
    ret
5:  mov x0, #-1
    ret
    .cfi_endproc
.size below, .-below

// A switch in a loop: its table's address is made before the loop and kept. An arm that falls into
// the switch stands before it, and before that arm, on a way that leaves, another address is made
// into the same register. `kept_table(ops)` runs the operations up to a 0, and returns what another
// address holds for one past 3.
.globl kept_table
.type kept_table, %function
kept_table:
    .cfi_startproc
    adrp x8, kept_places
    add x8, x8, :lo12:kept_places
    mov x2, #0
    b 11f
19: adrp x8, kept_other
    add x8, x8, :lo12:kept_other
    ldr x8, [x8]
    mov x0, x8
    ret
13: bti j
    add x2, x2, #1
11: ldrb w9, [x0], #1
    cmp w9, #3
    b.hi 19b
    adr x10, 12f
    ldrb w11, [x8, w9, uxtw]
    add x10, x10, w11, sxtb #2
    br x10
12: bti j
    mov x0, x2
    ret
14: bti j
    lsl x2, x2, #1
    b 11b
15: bti j
    sub x2, x2, #3
    b 11b
    .cfi_endproc
.size kept_table, .-kept_table

// Numbers that go round the end, as addresses and offsets: an analysis of the registers adds them
// as the processor does. `far_numbers(0)` returns 0; what stands past the branch is not run, and
// is read all the same.
.globl far_numbers
.type far_numbers, %function
far_numbers:
    .cfi_startproc
    movz x9, #0x8000, lsl #48    // the least number there is
    movn x14, #0x8000, lsl #48   // and the greatest
    mov x12, sp
    sub x10, sp, x9
    add x11, x10, x9             // the stack's address again
    cbz x0, 1f
    add x15, sp, x14
    ldr x13, [x15, #16]
    str x13, [x15]
    ldr x13, [x10, #-8]
    str x13, [x10, #8]
    add x11, x11, x9
    add x11, x11, x9
    sub x11, x11, x9
    sub x11, x11, x14
    str x13, [x11]
1:  sub x0, x11, x12
    ret
    .cfi_endproc
.size far_numbers, .-far_numbers

// The ways a jump is come by that the order of the instructions does not show. Unmarked: their
// places have to be found.

// A jump through an address made here, in a loop: the first time to one place, after that to the
// one a way back says. `next_place(n)` returns 11 n + 12.
.globl next_place
.type next_place, %function
next_place:
    .cfi_startproc
    mov x2, #0
    adr x8, .Lfirst
.Lagain:
    br x8
.Lfirst:
    add x2, x2, #1
    adr x8, .Lsecond
    b .Lagain
.Lsecond:
    add x2, x2, #10
    cbz x0, .Ldone
    sub x0, x0, #1
    adr x8, .Lfirst
    b .Lagain
.Ldone:
    mov x0, x2
    ret
    .cfi_endproc
.size next_place, .-next_place

// A switch in a loop whose first index is below 2, and whose later ones are compared at the loop's
// end. `rotated(in, first)` adds what the cases say until `in` gives an index past 3.
.globl rotated
.type rotated, %function
rotated:
    .cfi_startproc
    mov x2, #0
    and w1, w1, #1
    adrp x9, rotated_places
    add x9, x9, :lo12:rotated_places
.Lrotate:
    adr x10, .Lone
    ldrb w11, [x9, w1, uxtw]
    add x10, x10, w11, uxtw #2
    br x10
.Lone:
    add x2, x2, #1
    b .Lturn
.Ltwo:
    add x2, x2, #10
    b .Lturn
.Lthree:
    add x2, x2, #100
    b .Lturn
.Lfour:
    add x2, x2, #1000
.Lturn:
    ldrb w1, [x0], #1
    cmp w1, #3
    b.ls .Lrotate
    mov x0, x2
    ret
    .cfi_endproc
.size rotated, .-rotated

// The table's address is kept in the frame; another is kept at the same offset while the stack
// pointer is lower. `moved(index)` returns 70 or 80.
.globl moved
.type moved, %function
moved:
    .cfi_startproc
    sub sp, sp, #48
    adrp x9, moved_right
    add x9, x9, :lo12:moved_right
    str x9, [sp, #8]
    sub sp, sp, #16
    adrp x9, moved_wrong
    add x9, x9, :lo12:moved_wrong
    str x9, [sp, #8]
    add sp, sp, #16
    ldr x9, [sp, #8]
    cmp w0, #1
    b.hi .Lpast
    adr x10, .Lseventy
    ldrb w11, [x9, w0, uxtw]
    add x10, x10, w11, uxtw #2
    br x10
.Lseventy:
    mov x0, #70
    b .Lpast
.Leighty:
    mov x0, #80
.Lpast:
    add sp, sp, #48
    ret
    .cfi_endproc
.size moved, .-moved

// The second case of the first switch is come to by its table alone: what stands above it, in the
// first, says nothing of w1 there, and the second switch has no bound. Its places are marked.
.globl stale
.type stale, %function
stale:                       // (which, index, value, x3)
    .cfi_startproc
    cmp w0, #1
    b.hi .Lstale_done
    adrp x9, stale_two
    add x9, x9, :lo12:stale_two
    adr x10, .Lsum
    ldrb w11, [x9, w0, uxtw]
    add x10, x10, w11, uxtw #2
    br x10
.Lsum:
    bti j
    and w1, w3, #1
    add x0, x2, w1, uxtw
    b .Lstale_done
.Lpick:
    bti j
    adrp x9, stale_four
    add x9, x9, :lo12:stale_four
    adr x10, .Lthirty
    ldrb w11, [x9, w1, uxtw]
    add x10, x10, w11, uxtw #2
    br x10
.Lthirty:
    bti j
    mov x0, #30
    b .Lstale_done
.Lforty:
    bti j
    mov x0, #40
    b .Lstale_done
.Lfifty:
    bti j
    mov x0, #50
    b .Lstale_done
.Lsixty:
    bti j
    mov x0, #60
.Lstale_done:
    ret
    .cfi_endproc
.size stale, .-stale

// A run that keeps the frame pointer for itself, and hands on: it is read where it is called.
.type keeping_run, %function
keeping_run:
    .cfi_startproc
    stp x29, x30, [sp, #-16]!
    mov x29, sp
    ldp x29, x30, [sp], #16
    ret
    .cfi_endproc
.size keeping_run, .-keeping_run

// A function that saves some of what a call keeps only on the way that changes it, by its frame
// pointer, after a run has pushed that pointer and taken it back. `kept_over_a_run(n)` is 3 n + 1.
.globl kept_over_a_run
.type kept_over_a_run, %function
kept_over_a_run:
    .cfi_startproc
    stp x29, x30, [sp, #-48]!
    mov x29, sp
    str x19, [x29, #16]
    mov x19, x0
    bl keeping_run
    cbz x19, .Lnone
    str x20, [x29, #24]
    add x20, x19, x19, lsl #1
    add x19, x20, #1
    ldr x20, [x29, #24]
    mov x0, x19
    b .Lback
.Lnone:
    mov x0, #1
.Lback:
    ldr x19, [x29, #16]
    ldp x29, x30, [sp], #48
    ret
    .cfi_endproc
.size kept_over_a_run, .-kept_over_a_run

// A switch as GCC writes it, the sum in another register than its base, which is a case of it too,
// in a function that goes by a label kept in data where the table's register holds nothing yet.
// `gcc_switch(0, n)` is 30; `gcc_switch(1, n)` goes by the switch: 0 goes round to 1, 1 gives 20,
// and past that 7.
.globl gcc_switch
.type gcc_switch, %function
gcc_switch:
    .cfi_startproc
    cbz w0, .Laway
    adrp x6, gcc_places
    add x6, x6, :lo12:gcc_places
.Lswitch:
    cmp w1, #1
    b.hi .Lbeyond
    ldrb w2, [x6, w1, uxtw]
    adr x3, .Lround
    add x4, x3, w2, sxtb #2
    br x4
.Lround:
    mov w1, #1
    b .Lswitch
.Ltwenty:
    mov x0, #20
    ret
.Lbeyond:
    mov x0, #7
    ret
.Laway:
    adrp x5, gcc_away
    ldr x5, [x5, :lo12:gcc_away]
    br x5
.Lthirty_of_it:
    mov x0, #30
    ret
    .cfi_endproc
.size gcc_switch, .-gcc_switch

// Switches upon a value that the compiler knew to be one of its cases, so that nothing compares it.
// `of_few(n)` is 11, 22 or 33 for 0, 1 and 2, and the table after its own begins where that ends.
.globl of_few
.type of_few, %function
of_few:
    .cfi_startproc
    adrp x9, few_places
    add x9, x9, :lo12:few_places
    adr x10, .Lfew
    ldrb w11, [x9, x0]
    add x10, x10, x11, lsl #2
    br x10
.Lfew:
    mov x0, #11
    ret
.Lfew_two:
    mov x0, #22
    ret
.Lfew_three:
    mov x0, #33
    ret
    .cfi_endproc
.size of_few, .-of_few

// One whose case is read from a table itself: `of_bytes(text, n)` adds up 100 for each letter, 10
// for each digit and 1 for anything else. And one whose table's address is in a register that on
// a way not taken holds something else: with no text it is 0.
.globl of_bytes
.type of_bytes, %function
of_bytes:
    .cfi_startproc
    stp x29, x30, [sp, #-32]!
    .cfi_def_cfa_offset 32
    .cfi_offset w29, -32
    .cfi_offset w30, -24
    str x19, [sp, #16]
    .cfi_offset w19, -16
    mov x29, sp
    mov x4, #0
    mov x5, #0
    adrp x2, byte_kinds
    add x2, x2, :lo12:byte_kinds
    cbz x1, .Lother_address
    adrp x19, kind_places
    add x19, x19, :lo12:kind_places
.Lbytes:
    cmp x5, x1
    b.eq .Lcounted
    ldrb w6, [x0, x5]
    add x5, x5, #1
    lsr w7, w6, #4
    adr x8, .Lletter
    ldrb w7, [x2, x7]
    ldrb w9, [x19, x7]
    add x8, x8, x9, lsl #2
    br x8
.Lletter:
    add x4, x4, #100
    b .Lbytes
.Ldigit:
    add x4, x4, #10
    b .Lbytes
.Lelse:
    add x4, x4, #1
    b .Lbytes
.Lother_address:
    ldr x19, [sp, #16]
    b .Lbytes
.Lcounted:
    mov x0, x4
    ldr x19, [sp, #16]
    ldp x29, x30, [sp], #32
    ret
    .cfi_endproc
.size of_bytes, .-of_bytes

.data
.balign 8
gcc_away:
    .quad .Lthirty_of_it

.section .rodata
rotated_places:
    .byte 0, (.Ltwo - .Lone) / 4, (.Lthree - .Lone) / 4, (.Lfour - .Lone) / 4
moved_right:
    .byte 0, (.Leighty - .Lseventy) / 4
moved_wrong:
    .byte 0, 0
gcc_places:
    .byte 0, (.Ltwenty - .Lround) / 4
few_places:
    .byte 0, (.Lfew_two - .Lfew) / 4, (.Lfew_three - .Lfew) / 4
byte_kinds:
    .byte 2, 2, 2, 1, 0, 0, 0, 0, 2, 2, 2, 2, 2, 2, 2, 2
kind_places:
    .byte 0, (.Ldigit - .Lletter) / 4, (.Lelse - .Lletter) / 4
stale_two:
    .byte 0, (.Lpick - .Lsum) / 4
stale_four:
    .byte 0, (.Lforty - .Lthirty) / 4, (.Lfifty - .Lthirty) / 4, (.Lsixty - .Lthirty) / 4
kept_places:
    .byte 0, (13b - 12b) / 4, (14b - 12b) / 4, (15b - 12b) / 4
.balign 8
kept_other:  // read as a table it would send every operation to the end
    .byte 0, 0, 0, 0, 1, 0, 0, 0
below_table:
    .byte 0, (3b - 2b) / 4, (4b - 2b) / 4
