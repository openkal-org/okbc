// A program with variables of its own for each thread, as a compiler lays them out for one: at
// offsets from the thread pointer that stand in its code. With them one of a library's, for which
// it has room itself; and what else it asks of a system by an instruction.
long write(int fd, const void* bytes, unsigned long count);
int run_apart(void (*function)(void*), void* argument);  // the C library's: a thread, waited for
int pthread_atfork(void (*before)(void), void (*here)(void), void (*there)(void));
long share(long by);  // of shared.c
long* shared_at(void);
long advance(long by);    // of early.c
long name_both(long by);  // of names.c
extern __thread long shared;

static long seen = 5;
static __thread long counted = 40;
static __thread long* pointed = &seen;
static __thread char wide[70] __attribute__((aligned(64)));

static void say(const char* text) {
    unsigned long length = 0;
    while (text[length])
        ++length;
    write(1, text, length);
}
static void number(long value) {
    char digits[24];
    int at = sizeof digits;
    const int below = value < 0;
    if (below)
        value = -value;
    do
        digits[--at] = (char)('0' + value % 10), value /= 10;
    while (value);
    if (below)
        digits[--at] = '-';
    write(1, digits + at, sizeof digits - at);
    say("\n");
}

// The thread pointer read into a register that a call changes, into the link register and into
// x0, between a comparison and the branch that goes by it: nothing else is changed. 0 where so.
long pointers(void);
__asm__(".text\n.p2align 2\n.globl pointers\n.type pointers, %function\n"
        "pointers:\n"
        "    .cfi_startproc\n"
        "    stp x29, x30, [sp, #-16]!\n"
        "    mov x0, #100\n    mov x1, #101\n    mov x9, #109\n    mov x17, #117\n"
        "    movi v3.16b, #7\n    movi v20.16b, #9\n"
        "    subs x2, x1, #101\n"
        "    mrs x5, tpidr_el0\n"
        "    b.ne 1f\n"
        "    b.lo 1f\n"
        "    mov x30, #130\n"
        "    mrs x6, tpidr_el0\n"
        "    sub x30, x30, #130\n"
        "    cbnz x30, 1f\n"
        "    mrs x30, tpidr_el0\n"
        "    cmp x30, x5\n"
        "    b.ne 1f\n"
        "    sub x0, x0, #100\n    cbnz x0, 1f\n"
        "    mrs x0, tpidr_el0\n"
        "    sub x0, x0, x6\n    cbnz x0, 1f\n"
        "    sub x1, x1, #101\n    sub x9, x9, #109\n    sub x17, x17, #117\n"
        "    orr x0, x1, x9\n    orr x0, x0, x17\n"
        "    umov w1, v3.b[9]\n    umov w9, v20.b[15]\n"
        "    sub w1, w1, #7\n    sub w9, w9, #9\n"
        "    orr w1, w1, w9\n    orr x0, x0, x1\n"
        "    b 2f\n"
        "1:  mov x0, #1\n"
        "2:  ldp x29, x30, [sp], #16\n"
        "    ret\n"
        "    .cfi_endproc\n"
        ".size pointers, .-pointers\n");

// A system call, which keeps every register but x0: what it gives, more what is changed of two
// others.
static long system_call(long which, const char* text, long count) {
    register long x8 __asm__("x8") = which;
    register long x0 __asm__("x0") = 1;
    register const char* x1 __asm__("x1") = text;
    register long x2 __asm__("x2") = count;
    register long x9 __asm__("x9") = 9;
    __asm__ volatile("svc #0" : "+r"(x0), "+r"(x1), "+r"(x9) : "r"(x8), "r"(x2) : "memory");
    return x0 + (x1 - text) * 1000 + (x9 - 9) * 1000;
}

// A system call whose arguments a function sets that the compiler made of what several places had
// in common: it tells of 6 bytes, where its caller was told of none.
long called_apart(const char* text, long none);
__asm__(".text\n.p2align 2\n.globl called_apart\n.type called_apart, %function\n"
        "called_apart:\n"
        "    .cfi_startproc\n"
        "    stp x29, x30, [sp, #-16]!\n"
        "    mov x2, x1\n"
        "    mov x1, x0\n"
        "    mov w8, #64\n"
        "    bl arguments\n"
        "    svc #0\n"
        "    ldp x29, x30, [sp], #16\n"
        "    ret\n"
        "    .cfi_endproc\n"
        ".size called_apart, .-called_apart\n"
        ".type arguments, %function\n"
        "arguments:\n"
        "    .cfi_startproc\n"
        "    mov x0, #1\n"
        "    mov x2, #6\n"
        "    ret\n"
        "    .cfi_endproc\n"
        ".size arguments, .-arguments\n");

// An instruction that a linker moved out of line, for an erratum of a processor.
long moved(const long* of);
__asm__(".text\n.p2align 2\n.globl moved\n.type moved, %function\n"
        "moved:\n"
        "    .cfi_startproc\n"
        "    mov x1, #1\n"
        "    b 2f\n"
        "1:  add x0, x0, x1\n"
        "    ret\n"
        "    .cfi_endproc\n"
        ".size moved, .-moved\n"
        "2:  ldr x0, [x0, #8]\n"
        "    b 1b\n");

static long ticks(void) {
    long before, after, every;
    __asm__ volatile("mrs %0, cntvct_el0\nisb\nmrs %1, cntvct_el0\nmrs %2, cntfrq_el0"
                     : "=r"(before), "=r"(after), "=r"(every));
    return after > before && every > 0;
}

static long bump(long by) {
    counted += by;
    wide[by] += 1;
    return *pointed * 100000 + counted * 100 + (long)((unsigned long)wide & 63) * 10 + wide[by];
}
static long* there;
static void other(void* by) {
    number(bump((long)by));
    number(bump((long)by));
    number(share(2));
    number(shared);
    number(name_both(1));
    number(advance(5));
    there = &counted;
}

int main(void) {
    number(bump(1));
    number(share(3));
    shared += 4;
    number(share(0));
    number(name_both(1));
    number(advance(2));
    if (run_apart(other, (void*)2))
        return 1;
    number(bump(3));
    number(share(0));
    number(name_both(0));
    number(advance(0));
    say(there == &counted ? "one place\n" : "two places\n");
    say(shared_at() == &shared ? "the program's own\n" : "another\n");
    say("pointers ");
    number(pointers());
    number(system_call(64, "called\n", 7));
    number(system_call(20, "", 0));
    number(called_apart("apart\n", 0));
    say("moved ");
    number(moved((const long[]){1, 41}));
    say("ticks ");
    number(ticks());
    say("forks ");
    number(pthread_atfork(0, 0, 0));
    return 7;
}
