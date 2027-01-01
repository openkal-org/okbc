// The program that opens library.c: through openkal's loader where it is an image, and with the
// library linked in where it is a program of Linux (native.c).
typedef unsigned long u64;
typedef u64 jump_buffer[24];
int setjmp(u64* buffer) __attribute__((returns_twice));
void longjmp(u64* buffer, int value) __attribute__((noreturn));
void say(const char* text, u64 length);
void kal_exit(int status) __attribute__((noreturn));
long kal_space_start(void (*entry)(void*), void* argument, void* stack_top, u64* child);
struct oki_image;
int oki_open(const char* name, unsigned flags, struct oki_image** out, char* why, u64 size);
void* oki_symbol(struct oki_image* image, const char* name);
void oki_close(struct oki_image* image);

#define OFFERED __attribute__((visibility("default"), noinline))

OFFERED void number(const char* name, long value) {
    char line[96];
    int n = 0;
    while (*name)
        line[n++] = *name++;
    line[n++] = ' ';
    u64 rest = value < 0 ? (u64)-value : (u64)value;
    if (value < 0)
        line[n++] = '-';
    char digits[24];
    int d = 0;
    do
        digits[d++] = (char)('0' + rest % 10), rest /= 10;
    while (rest);
    while (d)
        line[n++] = digits[--d];
    line[n++] = '\n';
    say(line, (u64)n);
}

__attribute__((visibility("default"))) long shared = 11;
OFFERED long twice(long value) {
    return value * 2;
}
OFFERED long policy(void) {
    return 7;
}
OFFERED void abort(void) {
    number("aborted", 0);
    kal_exit(4);
}
// What a thread has of the variables of this image, as a front end has it: the function lies where
// the note says, a module calls it once for each thread, and keeps what it gives.
static long mine;
__attribute__((noinline, section(".area"))) static long* area(void) {
    long* at = &mine;
    __asm__("" : "+r"(at));
    return at;
}
#ifdef NOTED
__asm__(".section .note.okbc, \"a\", %note\n.p2align 2\n"
        ".word 5, 88, 1\n.asciz \"okbc\"\n.p2align 2\n"
        ".xword 0x200000\n.zero 80\n"
        ".previous\n");
#endif

static long (*forth)(long, double);
OFFERED long back(long depth, double with) {
    if (depth <= 0)
        return (long)(with * 8);
    if (area() != &mine)
        number("not the program's own", depth), kal_exit(5);
    const long got = forth(depth - 1, with + 0.5);
    shared += depth & 1;
    return got + 2;
}

static jump_buffer resume_at;
static char entry_stack[4096] __attribute__((aligned(16)));
static void begin(void* unused) {
    (void)unused;
    longjmp(resume_at, 1);
}
OFFERED int copy(void) {
    u64 child = 0;
    if (setjmp(resume_at))
        return 0;
    kal_space_start(begin, 0, entry_stack + sizeof entry_stack, &child);
    return 1;
}

static void goes(u64* buffer, long value) {
    number("gone from the program with", value);
    longjmp(buffer, (int)value);
}

struct four {
    double x[4];
};
struct big {
    long x[5];
};

static void left(struct oki_image* library) {
    void (*leaves)(u64*, long) = (void (*)(u64*, long))oki_symbol(library, "leaves");
    jump_buffer buffer;
    volatile long tries = 0;
    const int with = setjmp(buffer);
    if (with < 6) {
        tries = tries + 1;
        leaves(buffer, with + 1);
    }
    number("left by the library", tries * 100 + with);
}

void cases(void) {
    struct oki_image* library = 0;
    char why[128] = {0};
    if (oki_open("library.okso", 0, &library, why, sizeof why)) {
        say(why, 1);
        kal_exit(3);
    }
#define NAMED(type, name) type = (__typeof__(name))oki_symbol(library, #name)
    long (*many)(long, long, long, long, long, long, long, long, long, long, long) =
        (__typeof__(many))oki_symbol(library, "many");
    double (*floats)(double, float, double, float, double, double, double, double) =
        (__typeof__(floats))oki_symbol(library, "floats");
    struct four (*vectors)(double) = (__typeof__(vectors))oki_symbol(library, "vectors");
    struct big (*wide)(long) = (__typeof__(wide))oki_symbol(library, "wide");
    long (*switched)(long) = (__typeof__(switched))oki_symbol(library, "switched");
    long (*comes_back)(void (*)(u64*, long)) = (__typeof__(comes_back))oki_symbol(library, "comes_back");
    int (*copies)(long, double) = (__typeof__(copies))oki_symbol(library, "copies");
    long (*swapped)(long, long) = (__typeof__(swapped))oki_symbol(library, "swapped");
    long (*policies)(void) = (__typeof__(policies))oki_symbol(library, "policies");
    long (*steps)(const unsigned char*, long) = (__typeof__(steps))oki_symbol(library, "steps");
    long (*const* table)(long) = (__typeof__(table))oki_symbol(library, "table");
    forth = (__typeof__(forth))oki_symbol(library, "forth");

    number("many", many(1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11));
    number("floats", (long)(floats(1.5, 2.5f, 3.5, 4.5f, 5.5, 6.5, 7.5, 8.5) * 8));
    const struct four v = vectors(1.25);
    number("vectors", (long)((v.x[0] + v.x[1] * 10 + v.x[2] * 100 + v.x[3] * 1000) * 4));
    const struct big b = wide(70);
    number("wide", b.x[0] + b.x[1] * 10 + b.x[2] * 100 + b.x[3] * 1000 + b.x[4] * 10000);
    number("through its data", table[0](4) * 1000 + table[1](4));
    for (long which = 0; which < 8; ++which)
        number("switch", switched(which));
    number("policies", policies());
    number("steps", steps((const unsigned char*)"\1\0\2\1\0\3", 9));
    number("swapped", swapped(3, 4));
    number("swapped", swapped(50, 60));
    number("forth and back", forth(9, 0.5));
    left(library);
    number("come back into the library", comes_back(goes));
    number("deep", forth(DEEP, 1.0));
    number("shared", shared);
    const int parent = copies(shared, 2.5);
    number(parent ? "parent" : "child", shared);
    if (!parent)
        kal_exit(0);
    oki_close(library);
}
