// A switch whose targets lie further apart than the 65520 places one `br_table` may have: the
// table of the switch has three, and the instructions between the second and the third are never
// come to. `far_switch(which)` returns 70, 80 or 90 for 0, 1 and 2, and -1 past them.
.text
.p2align 2
.globl far_switch
.type far_switch, %function
far_switch:
    .cfi_startproc
    cmp w0, #2
    b.hi .Lpast
    adrp x1, far_places
    add x1, x1, :lo12:far_places
    ldr w1, [x1, w0, uxtw #2]
    adr x2, .Lfar_zero
    add x1, x2, w1, sxtw #2
    br x1
.Lfar_zero:
    mov x0, #70
    ret
.Lfar_one:
    mov x0, #80
    ret
    .rept 70000
    udf #0
    .endr
.Lfar_two:
    mov x0, #90
    ret
.Lpast:
    mov x0, #-1
    ret
    .cfi_endproc
.size far_switch, .-far_switch

.section .rodata
.balign 4
far_places:
    .word 0, (.Lfar_one - .Lfar_zero) / 4, (.Lfar_two - .Lfar_zero) / 4
