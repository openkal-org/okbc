// A library that a program opens as it runs: it calls the program's functions by their names, has
// the address of its data, is called through pointers from there, and is left and come back into
// from the middle.
typedef unsigned long u64;
typedef unsigned __int128 u128;
typedef u64 jump_buffer[24];
int setjmp(u64* buffer) __attribute__((returns_twice));
void longjmp(u64* buffer, int value) __attribute__((noreturn));

// The program's.
extern long shared;
void number(const char* name, long value);
long twice(long value);
long back(long depth, double with);
int copy(void);
void abort(void);

static long counter = 5;
static long* const own = &counter;  // a word that moves with the library
static long added(long value) {
    return value * 3 + *own;
}
// One of its own and one of the program's.
long (*const table[2])(long) = {added, twice};

__attribute__((constructor)) static void begins(void) {
    number("the library begins with", table[0](shared));
}
__attribute__((destructor)) static void ends(void) {
    number("the library ends with", counter);
}

// What the program may have one of its own of: it has of the first.
__attribute__((weak)) long policy(void) {
    return 1;
}
__attribute__((weak)) long other_policy(void) {
    return 2;
}
long policies(void) {
    return policy() * 10 + other_policy();
}

long many(long a, long b, long c, long d, long e, long f, long g, long h, long i, long j, long k) {
    *own += k;
    return a + 2 * b + 3 * c + 4 * d + 5 * e + 6 * f + 7 * g + 8 * h + 9 * i + 10 * j + 11 * k;
}
double floats(double a, float b, double c, float d, double e, double f, double g, double h) {
    return a + b * 2 + c * 3 + d * 4 + e * 5 + f * 6 + g * 7 + h * 8;
}
struct four {
    double x[4];
};
struct four vectors(double a) {
    return (struct four){{a, a * 2, a * 3, a * 4}};
}
struct big {
    long x[5];
};
struct big wide(long a) {
    return (struct big){{a, a + 1, a + 2, a + 3, a + 4}};
}

long switched(long which) {
    switch (which) {
        case 0: return twice(1);
        case 1: return 100 + counter;
        case 2: number("switched", 2); return 7;
        case 3: return added(9);
        case 4: return -4;
        case 5: return shared;
        case 6: return 66;
        default: return -1;
    }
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

// The library and the program call each other, a level each.
long forth(long depth, double with) {
    if (depth <= 0)
        return (long)(with * 4);
    if (area() != &mine)
        number("not the library's own", depth), abort();
    const long got = back(depth - 1, with + 0.25);
    shared += depth & 1;
    return got + 1;
}

// Out of here, into the program.
void leaves(u64* buffer, long value) {
    const long kept = twice(value);
    longjmp(buffer, (int)kept);
}
// And out of the program, into here.
long comes_back(void (*goes)(u64*, long)) {
    jump_buffer buffer;
    volatile long tries = 0;
    const long kept = added(shared);
    const double whole = (double)kept * 0.5;
    const int with = setjmp(buffer);
    if (with < 3) {
        tries = tries + 1;
        goes(buffer, with + 1);
    }
    return kept * 1000 + tries * 100 + with + (long)(whole * 2);
}

// A copy of the program is begun while this is there.
__attribute__((noinline)) static int beneath(long a, double d) {
    const long p = a * 3 + shared, q = a * 5 + shared, r = a * 7;
    const double e = d * 1.5, f = d * 2.5;
    const int parent = copy();
    number(parent ? "parent, in the library" : "child, in the library",
           p + 10 * q + 100 * r + (long)(e * 8 + f * 16) + counter);
    return parent;
}
int copies(long a, double d) {
    const long kept = a * 1001;
    const int parent = beneath(a + 1, d + 1);
    number(parent ? "parent, in the library still" : "child, in the library still", kept);
    return parent;
}

// 16 bytes at once.
static u128 pair;
long swapped(long a, long b) {
    const u128 next = (u128)(u64)a << 64 | (u64)b;
    u128 seen = pair;
    while (!__atomic_compare_exchange_n(&pair, &seen, next, 0, __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST)) {
    }
    return (long)(u64)(seen >> 64) + (long)(u64)seen;
}
