// A program linked statically, in the places where musl is what makes one: how it begins, its
// thread pointer, how it begins and ends a thread, and its system calls by their instruction.
// FIXED: linked to lie at one address. ZEROS: with that much memory that begins as zeros.
typedef unsigned long u64;
typedef struct {
    unsigned type, flags;
    u64 offset, address, physical, file_size, size, align;
} header;

static long call(long number, long a, long b, long c, long d) {
    register long x8 __asm__("x8") = number;
    register long x0 __asm__("x0") = a;
    register long x1 __asm__("x1") = b;
    register long x2 __asm__("x2") = c;
    register long x3 __asm__("x3") = d;
    __asm__ volatile("svc 0" : "+r"(x0) : "r"(x8), "r"(x1), "r"(x2), "r"(x3) : "memory", "cc");
    return x0;
}
enum { write_to = 64, end = 93, end_all = 94, wait_word = 98, number_of = 178, give_up = 215 };

static u64 length_of(const char* text) {
    u64 out = 0;
    while (text[out])
        ++out;
    return out;
}
static void say(const char* text) {
    call(write_to, 1, (long)text, (long)length_of(text), 0);
}
static void number(const char* name, long value) {
    char line[64];
    int n = 0;
    while (*name)
        line[n++] = *name++;
    line[n++] = ' ';
    if (value < 0)
        value = -value, line[n++] = '-';
    char digits[24];
    int d = 0;
    do
        digits[d++] = (char)('0' + value % 10), value /= 10;
    while (value);
    while (d)
        line[n++] = digits[--d];
    line[n++] = '\n';
    call(write_to, 1, (long)line, n, 0);
}

// As musl's crt1, its `clone`, `__unmapself` and `vfork` are.
__asm__(".text\n.global _start\n.type _start, %function\n"
        "_start:\n"
        "    mov x29, #0\n"
        "    mov x30, #0\n"
        "    mov x0, sp\n"
        "    and sp, x0, #-16\n"
        "    b start_c\n"
        ".global clone_as_musl\n.type clone_as_musl, %function\n"
        "clone_as_musl:\n"
        "    and x1, x1, #-16\n"
        "    stp x0, x3, [x1, #-16]!\n"
        "    uxtw x0, w2\n"
        "    mov x2, x4\n"
        "    mov x3, x5\n"
        "    mov x4, x6\n"
        "    mov x8, #220\n"
        "    svc #0\n"
        "    cbz x0, 1f\n"
        "    ret\n"
        "1:  mov x29, #0\n"
        "    ldp x1, x0, [sp], #16\n"
        "    blr x1\n"
        "    mov x8, #93\n"
        "    svc #0\n"
        ".global unmap_self\n.type unmap_self, %function\n"
        "unmap_self:\n"
        "    mov x8, #215\n"
        "    svc #0\n"
        "    mov x8, #93\n"
        "    svc #0\n"
        ".global vfork_as_musl\n.type vfork_as_musl, %function\n"
        "vfork_as_musl:\n"
        "    mov x8, #220\n"
        "    mov x0, #0x4111\n"
        "    mov x1, #0\n"
        "    svc #0\n"
        "    b given\n");
int clone_as_musl(int (*function)(void*), void* stack, int flags, void* argument, int* told,
                  void* pointer, int* cleared);
_Noreturn void unmap_self(void* base, u64 size);
int vfork_as_musl(void);
__attribute__((used, noinline)) long given(long result) {
    return result;
}

// What a system call keeps, where the process is copied beneath it: registers that a call need not
// keep, a vector whole, and the flags. 0 where all is there; what the call gives goes to `*out`.
long across(long* out);
__asm__(".text\n.global across\n.type across, %function\n"
        "across:\n"
        "    mov x9, #9\n    mov x10, #10\n    mov x17, #17\n    mov x12, x0\n"
        "    movi v1.16b, #3\n    movi v20.16b, #5\n"
        "    cmp x9, x10\n"
        "    mov x8, #220\n    mov x0, #17\n    mov x1, #0\n"
        "    svc #0\n"
        "    b.ge 1f\n"
        "    str x0, [x12]\n"
        "    sub x9, x9, #9\n    sub x10, x10, #10\n    sub x17, x17, #17\n"
        "    orr x0, x9, x10\n    orr x0, x0, x17\n    orr x0, x0, x1\n"
        "    umov w9, v1.b[1]\n    umov w10, v20.b[14]\n"
        "    sub w9, w9, #3\n    sub w10, w10, #5\n"
        "    orr w9, w9, w10\n    orr x0, x0, x9\n"
        "    ret\n"
        "1:  mov x0, #1\n"
        "    ret\n");

static __thread long mine = 5;
static __thread char wide __attribute__((aligned(64))) = 1;
static const header* headers;
static long header_count, moved_by;
// The storage of a thread, laid out as the architecture has it, and its pointer.
static char* storage(char* room) {
    for (long i = 0; i < header_count; ++i)
        if (headers[i].type == 7) {
            const u64 align = headers[i].align;
            char* const pointer = (char*)(((u64)room + align - 1) / align * align);
            const char* from = (const char*)headers[i].address + moved_by;
            for (u64 k = 0; k < headers[i].size; ++k)
                pointer[(16 + align - 1) / align * align + k] =
                    k < headers[i].file_size ? from[k] : 0;
            return pointer;
        }
    return 0;
}

static char stacks[2][16384] __attribute__((aligned(4096)));
static char rooms[2][512];
static int told, held = 1;
static long kept[2];
static int works(void* argument) {
    mine += *(long*)argument;
    kept[0] = mine, kept[1] = told == call(number_of, 0, 0, 0, 0);
    unmap_self(stacks[0], sizeof stacks[0]);
}
static int spawned(void* argument) {
    say("in a copy with a stack\n");
    return *(int*)argument;
}

static int twice(int value) {
    return 2 * value;
}
static int square(int value) {
    return value * value;
}
int (*const functions[2])(int) = {twice, square};
volatile int which = 1;

// Words that read as addresses: one of the middle of a function, which is no function's.
#ifdef FIXED
long half(long value);
__asm__(".text\n.global half\n.type half, %function\n"
        "half:\n"
        "    cbz x0, 1f\n"
        "    asr x0, x0, #1\n"
        "    b 2f\n"
        "inside_half:\n"
        "1:  mov x0, #-1\n"
        "2:  ret\n"
        ".section .rodata\n.p2align 3\n.global misread\nmisread: .quad inside_half\n.text\n");
extern const u64 misread;
#endif
#ifdef ZEROS
static volatile char zeros[ZEROS];
#endif
// A function that is not there: a linker writes a call of the next instruction.
extern void nobody(void) __attribute__((weak, visibility("hidden")));

__attribute__((used)) _Noreturn void start_c(long* stack) {
    const long count = stack[0];
    char** const arguments = (char**)(stack + 1);
    char** const environment = arguments + count + 1;
    long* pairs = (long*)environment;
    while (*pairs)
        ++pairs;
    long value[32] = {0};
    for (++pairs; pairs[0]; pairs += 2)
        if (pairs[0] < 32)
            value[pairs[0]] = pairs[1];
    headers = (const header*)value[3], header_count = value[5];
    for (long i = 0; i < header_count; ++i)
        if (headers[i].type == 6)
            moved_by = value[3] - (long)headers[i].address;
    char* const pointer = storage(rooms[0]);
    __asm__ volatile("msr tpidr_el0, %0" : : "r"(pointer));
    extern char _start[];
    number("arguments", count);
    say(arguments[1]), say(arguments[2]), say(environment[0]), say("\n");
    number("even", ((u64)stack & 15) == 0 && !arguments[count]);
    number("page", value[6]);
    number("told", value[4] == sizeof(header) && value[9] == (long)_start && value[25] != 0);
    if (nobody)
        nobody();
    ++mine;
    number("its own", mine * 10 + wide + ((long)&wide & 63));
    number("by a table", functions[which](7) + functions[which - 1](7));
#ifdef FIXED
    number("misread", half(which * 42) + (misread == 0));
#endif

#ifdef ZEROS
    zeros[ZEROS - 1] = zeros[ZEROS / 2] + 1;
    number("zeros", zeros[0] * 10 + zeros[ZEROS - 1]);
#endif

    long child = -1;
    const long lost = across(&child);
    number(child ? "kept" : "kept in the copy", lost);
    if (!child)
        call(end_all, 3, 0, 0, 0);
    if (!vfork_as_musl()) {
        say("in a copy\n");
        call(end_all, 4, 0, 0, 0);
    }
    int ends_with = 5;
    number("a process", clone_as_musl(spawned, stacks[1] + 1024, 0x4111, &ends_with, 0, 0, 0) > 0);

    long by = 30;
    const int begun = clone_as_musl(works, stacks[0] + sizeof stacks[0], 0x7d0f00, &by, &told,
                                    storage(rooms[1]), &held);
    while (__atomic_load_n(&held, __ATOMIC_ACQUIRE))
        call(wait_word, (long)&held, 0, 1, 0);
    number("a thread", begun > 0 && begun == told);
    number("its variables", kept[0] * 10 + kept[1]);
    number("still", mine);
    call(end_all, 7, 0, 0, 0);
    __builtin_trap();
}
