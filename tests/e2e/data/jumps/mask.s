// As musl's sigsetjmp does it: its own return address and x19 are kept beside what setjmp keeps, and
// each return of setjmp goes on here, the later ones long after this has returned.
.text
.p2align 2
.globl my_sigsetjmp
.type my_sigsetjmp, %function
my_sigsetjmp:
    .cfi_startproc
    cbz w1, my_setjmp
    str x30, [x0, #176]
    str x19, [x0, #184]
    mov x19, x0
    bl my_setjmp
    mov w1, w0
    mov x0, x19
    ldr x30, [x0, #176]
    ldr x19, [x0, #184]
    b behind_setjmp
    .cfi_endproc
.size my_sigsetjmp, .-my_sigsetjmp
