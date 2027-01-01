// A program that begins a copy of itself, as `fork` does over openkal: the copy longjmps to where
// `setjmp` stood before the copy was made and returns from there through its callers, which are not
// on its engine stack. What each caller kept in the registers a call keeps, whole and floating, is
// what it says; loops go on in the copy where they stood.
typedef unsigned long u64;
typedef u64 jump_buffer[24];
int my_setjmp(u64* buffer) __attribute__((returns_twice));
void my_longjmp(u64* buffer, int value) __attribute__((noreturn));
void say(const char* text, u64 length);
void kal_exit(int status) __attribute__((noreturn));
long kal_space_start(void (*entry)(void*), void* argument, void* stack_top, u64* child);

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

/* fork(2) over openkal.space: the state saved by setjmp, gone back to in the copy. */
static jump_buffer resume_at;
static char entry_stack[4096] __attribute__((aligned(16)));
static void begin(void* unused) {
    (void)unused;
    my_longjmp(resume_at, 1);
}
__attribute__((noinline)) static int copy(void) {
    u64 child = 0;
    if (my_setjmp(resume_at))
        return 0;
    kal_space_start(begin, 0, entry_stack + sizeof entry_stack, &child);
    return 1;
}

static volatile long in = 7;

__attribute__((noinline)) static int third(long a, double d) {
    const long p = a * 3 + in, q = a * 5 + in, r = a * 7 + in, s = a * 11 + in, t = a * 13 + in;
    const double e = d * 1.5, f = d * 2.5;
    const int parent = copy();
    number(parent ? "parent third" : "child third",
           p + 10 * q + 100 * r + 1000 * s + 10000 * t + (long)(e * 8 + f * 16));
    return parent;
}

__attribute__((noinline)) static int second(long a, double d) {
    const long p = a * 17, q = a * 19, r = a * 23, s = a * 29, t = a * 31, u = a * 37, v = a * 41,
               w = a * 43, x = a * 47, y = a * 53;
    const double e = d + 0.25, f = d + 0.5, g = d + 0.75, h = d + 1.25, i = d + 1.5, j = d + 2.0,
                 k = d + 3.0, l = d + 5.0;
    const int parent = third(a + 1, d + 1);
    number(parent ? "parent second" : "child second",
           p + q + r + s + t + u + v + w + x + y +
               (long)((e + f * 2 + g * 3 + h * 4 + i * 5 + j * 6 + k * 7 + l * 8) * 4));
    return parent;
}

static void deep(void) {
    const long kept = in * 1001;
    const int parent = second(in + 2, 0.5 * (double)in);
    number(parent ? "parent back with" : "child back with", kept);
    if (!parent)
        kal_exit(0);
}

__attribute__((noinline)) static long step(long x) {
    return x * x + in;
}

/* The copy is made in the middle of a turn of two loops, and both go on in it. */
static void looped(void) {
    long total = in;
    int child = 0;
    for (int outer = 0; outer < 3; ++outer)
        for (int inner = 0; inner < 4; ++inner) {
            total += step(total % 97 + inner);
            if (outer == 1 && inner == 2 && copy() == 0)
                child = 1;
            total += step(total % 89 + outer) * 3;
        }
    number(child ? "child looped" : "parent looped", total);
    if (child)
        kal_exit(0);
}

/* A copy in each turn, which does its turn and ends. */
static void turns(void) {
    long carried = in;
    for (int i = 0; i < 5; ++i) {
        if (copy() == 0) {
            number("turn in child", carried * 31 + i);
            kal_exit(0);
        }
        carried = carried * 7 + step(i);
    }
    number("turns carried", carried);
}

/* Beneath functions that keep no calling convention: what they were handed goes on in the copy. */
long through_others(long (*f)(long), long a);
static int is_copy;
static long maybe_copies(long which) {
    if (which == 2 || which == 9)
        is_copy |= copy() == 0;
    return which * 100 + in;
}
static void handed(void) {
    const long got = through_others(maybe_copies, in + 3);
    number(is_copy ? "child handed" : "parent handed", got);
    if (is_copy)
        kal_exit(0);
}

/* Copies of copies, each a turn further. */
static void chain(void) {
    long sum = 0;
    int depth = 0;
    for (; depth < 4; ++depth) {
        if (copy() != 0)
            break;
        sum += (depth + 1) * 11;
        number("chain child", sum);
    }
    number("chain ends at", depth * 100 + sum);
    if (depth > 0)
        kal_exit(0);
}

/* As a shell does: a place to come back to set before the copy, gone back to in the copy from the
 * function that set it, and from below it, past callers that are not on the engine's stack. */
static jump_buffer home;

__attribute__((noinline)) static void leave(int with) {
    my_longjmp(home, with);
}

__attribute__((noinline)) static void below(long n) {
    if (n > 0) {
        below(n - 1);
        number("never", n);
    }
    if (copy() == 0)
        leave(3);
    leave(5);
}

static void back(void) {
    volatile long turns = 0;
    const long before = in * 123;
    const int got = my_setjmp(home);
    if (got != 0) {
        number("came home with", got * 1000 + before + turns);
        if (got == 9 || got == 3)
            kal_exit(0);
        if (got == 2)
            below(3);
        return;
    }
    const int parent = copy();
    turns++;
    if (!parent)
        leave(9);
    leave(2);
}

// 16 bytes changed at once: what holds them for one thread is no other program's to let go of.
static unsigned __int128 pair = 1;
static long paired(void) {
    unsigned __int128 was = 1;
    const int is_changed = __atomic_compare_exchange_n(&pair, &was, (unsigned __int128)7 << 64 | 5, 0,
                                                       __ATOMIC_SEQ_CST, __ATOMIC_SEQ_CST);
    return is_changed * 100 + (long)(pair >> 64) * 10 + (long)pair;
}

void cases(void) {
    if (copy() == 0) {
        number("child", in);
        number("child, 16 bytes", paired());
        kal_exit(0);
    }
    number("parent, 16 bytes", paired());
    number("parent", in);
    deep();
    looped();
    turns();
    handed();
    chain();
    back();
    number("done", in);
}
