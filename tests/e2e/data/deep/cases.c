// Recursions far deeper than one engine stack holds, with arguments and results of every class the
// calling convention has, through pointers, and left from the bottom by longjmp. jump.s of ../jumps
// is setjmp and longjmp.
typedef long i64;
typedef unsigned long u64;
typedef unsigned __int128 u128;
int my_setjmp(u64* buffer) __attribute__((returns_twice));
void my_longjmp(u64* buffer, int value) __attribute__((noreturn));
void say(const char* text, u64 length);

static void number(const char* name, long value) {
    char line[64];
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

// What comes after a call that returns: enough that no compiler makes a loop of the recursion.
static volatile i64 sink;
#define AFTER (sink = sink + 1)

// Eleven integers: the ninth and on lie on the stack.
__attribute__((noinline)) static i64 many(i64 n, i64 a, i64 b, i64 c, i64 d, i64 e, i64 f, i64 g,
                                          i64 h, i64 i, i64 j) {
    if (n == 0)
        return a + 2 * b + 3 * c + 4 * d + 5 * e + 6 * f + 7 * g + 8 * h + 9 * i + 10 * j;
    const i64 r = many(n - 1, b, c, d, e, f, g, h, i, j, a + (n & 7));
    AFTER;
    return r + 1;
}

__attribute__((noinline)) static double floats(i64 n, double a, float b, double c, float d) {
    if (n == 0)
        return a + b + c + d;
    const double r = floats(n - 1, c, d, a + 1.0, b + 0.5f);
    AFTER;
    return r + 0.25;
}

// Returned through x8.
struct big {
    i64 x[5];
};
__attribute__((noinline)) static struct big wide(i64 n, struct big in) {
    if (n == 0)
        return in;
    struct big out = wide(n - 1, in);
    AFTER;
    out.x[n % 5] += n;
    return out;
}

// In x0 and x1.
__attribute__((noinline)) static u128 pair(i64 n) {
    if (n == 0)
        return 1;
    const u128 r = pair(n - 1);
    AFTER;
    return r * 3 + (u128)n;
}

// In four vector registers, and in one.
struct four {
    float a, b, c, d;
};
__attribute__((noinline)) static struct four turned(i64 n, struct four v) {
    if (n == 0)
        return v;
    struct four r = turned(n - 1, (struct four){v.b, v.c, v.d, v.a + 1});
    AFTER;
    r.a += 1;
    return r;
}
typedef float v4f __attribute__((vector_size(16)));
__attribute__((noinline)) static v4f lanes(i64 n, v4f v) {
    if (n == 0)
        return v;
    const v4f r = lanes(n - 1, v + 1);
    AFTER;
    return r + (v4f){1, 0, 0, 0};
}

// Two functions that call one another through a pointer.
static i64 (*volatile next)(i64, i64);
static i64 even(i64 n, i64 sum);
__attribute__((noinline)) static i64 odd(i64 n, i64 sum) {
    if (n == 0)
        return sum;
    next = even;
    const i64 r = next(n - 1, sum + n);
    AFTER;
    return r + 1;
}
__attribute__((noinline)) static i64 even(i64 n, i64 sum) {
    if (n == 0)
        return sum;
    next = odd;
    const i64 r = next(n - 1, sum ^ n);
    AFTER;
    return r + 2;
}

// A frame large enough to lie over what is under the stack pointer it was entered with.
__attribute__((noinline)) static i64 roomy(i64 n) {
    volatile char space[640];
    for (int i = 0; i < 640; i += 8)
        space[i] = (char)(n + i);
    if (n == 0)
        return space[8];
    const i64 r = roomy(n - 1);
    AFTER;
    return r + space[16];
}

static u64 buffer[24];
__attribute__((noinline)) static void dive(i64 n) {
    if (n == 0)
        my_longjmp(buffer, 5);
    dive(n - 1);
    AFTER;
}
__attribute__((noinline)) static i64 jumped(i64 n) {
    const i64 kept = n * 7;
    const int got = my_setjmp(buffer);
    if (got == 0)
        dive(n);
    return got + kept;
}

// A way back into the middle of a recursion, from far below it.
__attribute__((noinline)) static i64 middle(i64 n, i64 at) {
    if (n == at) {
        const int got = my_setjmp(buffer);
        if (got != 0)
            return got + at;
        dive(n * 3);
    }
    const i64 r = middle(n + 1, at);
    AFTER;
    return r + 1;
}

void cases(void) {
    number("many", many(100000, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10));
    number("floats", (long)(floats(20000, 1.0, 2.0f, 3.0, 4.0f) * 4));
    const struct big in = {{1, 2, 3, 4, 5}};
    const struct big out = wide(20000, in);
    number("wide", out.x[0] + 3 * out.x[1] + 5 * out.x[2] + 7 * out.x[3] + 11 * out.x[4]);
    const u128 both = pair(20000);
    number("pair-low", (long)both);
    number("pair-high", (long)(both >> 64));
    const struct four v = turned(20000, (struct four){1, 2, 3, 4});
    number("turned", (long)(v.a + 3 * v.b + 5 * v.c + 7 * v.d));
    const v4f l = lanes(20000, (v4f){0, 1, 2, 3});
    number("lanes", (long)(l[0] + l[1] + l[2] + l[3]));
    number("through", odd(20000, 1));
    number("roomy", roomy(5000));
    number("jumped", jumped(20000));
    number("middle", middle(0, 9000));
}
