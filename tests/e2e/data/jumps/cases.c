// What leaves the plain course of calls and returns: ways back to setjmp (across frames, into one
// activation of a recursion, again and again, with values live across them), a loop that jumps
// through a table of places in its own function, calls through a register as the last thing done,
// and 16 bytes changed as one. jump.s is setjmp and longjmp.
typedef unsigned long u64;
typedef u64 jump_buffer[24];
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

static jump_buffer far_buffer;
static volatile int sink;

__attribute__((noinline)) static void deep(int n) {
    if (n == 0)
        my_longjmp(far_buffer, 7);
    deep(n - 1);
    sink++;
}

__attribute__((noinline)) static long across(long a, long b, long c, double d) {
    volatile long seen = 0;
    const int got = my_setjmp(far_buffer);
    if (got == 0) {
        seen = a;
        deep(20);
        return -1;
    }
    return got + seen + a * 10 + b * 100 + c * 1000 + (long)(d * 8);
}

static u64* buffers[8];

__attribute__((noinline)) static long levels(int n, int target) {
    jump_buffer mine;
    const long kept = n * 1000 + target;
    buffers[n] = mine;
    const int got = my_setjmp(mine);
    if (got != 0)
        return got + kept;
    if (n == 0)
        my_longjmp(buffers[target], 11 + target);
    return levels(n - 1, target) + kept * 3;
}

__attribute__((noinline)) static long again(long start) {
    jump_buffer here;
    volatile int rounds = 0;
    long total = start;
    const int got = my_setjmp(here);
    total += got * 17 + start;
    if (++rounds < 6)
        my_longjmp(here, rounds);
    return total * 100 + rounds;
}

__attribute__((noinline)) static long two_places(long x) {
    jump_buffer first, second;
    long a = x * 3, b = x * 5;
    int got = my_setjmp(first);
    if (got == 1)
        return a + 1;
    got = my_setjmp(second);
    if (got == 2)
        my_longjmp(first, 1);
    if (got == 0) {
        my_longjmp(second, 2);
    }
    return b;
}

int my_sigsetjmp(u64* buffer, int mask) __attribute__((returns_twice));
static long mask = 3;
__attribute__((noinline)) int behind_setjmp(u64* buffer, int value) {
    static long kept;
    volatile long own[16];  // where the frames lay that are left
    for (int i = 0; i < 16; ++i)
        own[i] = value + i;
    if (value)
        mask = kept;
    else
        kept = mask;
    return value + (int)(own[7] - own[6]) - 1;
}

__attribute__((noinline)) static void away(u64* buffer, int n) {
    mask = 40 + n;
    if (n)
        away(buffer, n - 1);
    else
        my_longjmp(buffer, 6);
    sink++;
}

// Come back to through a function that had returned: from two places, with its mask and without.
__attribute__((noinline)) static long with_mask(long a, long b, int wanted) {
    jump_buffer first, second;
    volatile long rounds = 0;
    long total = a * 7;
    int got = my_sigsetjmp(first, wanted);
    total += got * 100 + mask;
    if (++rounds < 3)
        away(first, 4);
    got = my_sigsetjmp(second, 1);
    total += got * 1000 + b + mask;
    if (++rounds < 6)
        away(second, 2);
    return total * 10 + rounds;
}

long below(int which);
long kept_table(const unsigned char* operations);
long far_numbers(long beyond);
long next_place(long n);
long rotated(const unsigned char* in, long first);
long moved(unsigned index);
long stale(unsigned which, unsigned index, long value, long other);
long kept_over_a_run(long n);
long gcc_switch(int which, unsigned n);
long of_few(u64 n);
long of_bytes(const char* text, u64 n);

// Labels as values, gone to by way of a variable: the address is not the same on every way.
__attribute__((noinline)) static long goes(const unsigned char* in, long n) {
    void* to = &&add;
    long sum = 0;
again:
    goto* to;
add:
    sum += n;
    to = *in++ & 1 ? &&triple : &&flip;
    goto again;
triple:
    sum = sum * 3 + 1;
    to = *in++ & 1 ? &&add : &&flip;
    goto again;
flip:
    sum ^= 0x55;
    if (*in++ == 9)
        return sum;
    to = &&add;
    goto again;
}

// A loop that goes by a table of its labels kept in data, as an interpreter does.
__attribute__((noinline)) static long runs(const unsigned char* code) {
    static const void* const table[] = {&&stop, &&add, &&twice, &&less};
    long value = 1;
    goto* table[*code++];
add:
    value += 3;
    goto* table[*code++];
twice:
    value *= 2;
    goto* table[*code++];
less:
    value -= 1;
    goto* table[*code++];
stop:
    return value;
}

// A switch upon a byte of the frame after the frame's address has been given away: what was stored
// there before is not what bounds it. Each switch has enough cases to go by a table.
struct state {
    long a, b, c;
    int kind;
    void* next;
};
__attribute__((noinline)) static void fill(struct state* of, int kind) {
    of->a = 1, of->kind = kind;
}
__attribute__((noinline)) static long filled(int kind) {
    struct state of;
    of.kind = 0;
    fill(&of, kind);
    switch (of.kind) {
    case 0: say("a\n", 2); return 10;
    case 1: say("b\n", 2); return 21;
    case 2: say("c\n", 2); return 32;
    case 3: say("d\n", 2); return 43;
    case 4: say("e\n", 2); return 54;
    case 5: say("f\n", 2); return 65;
    case 6: say("g\n", 2); return 76;
    case 7: say("h\n", 2); return 87;
    case 8: say("i\n", 2); return 98;
    case 9: say("j\n", 2); return 109;
    case 10: say("k\n", 2); return 120;
    case 11: say("l\n", 2); return 131;
    case 12: say("m\n", 2); return 142;
    case 13: say("n\n", 2); return 153;
    default: return 99;
    }
}
// Bounded on the way into a loop, filled again within it.
__attribute__((noinline)) static long bounded(int first, int kind) {
    struct state of;
    of.kind = first & 1;
    long sum = 0;
    for (int i = 0; i < 2; ++i) {
        switch (of.kind) {
        case 0: say("a\n", 2); sum += 10; break;
        case 1: say("b\n", 2); sum += 21; break;
        case 2: say("c\n", 2); sum += 32; break;
        case 3: say("d\n", 2); sum += 43; break;
        case 4: say("e\n", 2); sum += 54; break;
        case 5: say("f\n", 2); sum += 65; break;
        case 6: say("g\n", 2); sum += 76; break;
        case 7: say("h\n", 2); sum += 87; break;
        case 8: say("i\n", 2); sum += 98; break;
        case 9: say("j\n", 2); sum += 109; break;
        case 10: say("k\n", 2); sum += 120; break;
        case 11: say("l\n", 2); sum += 131; break;
        case 12: say("m\n", 2); sum += 142; break;
        case 13: say("n\n", 2); sum += 153; break;
        default: sum += 1000;
        }
        fill(&of, kind);
    }
    return sum;
}
// Stored at a place of the frame that an index not known says.
__attribute__((noinline)) static long indexed(int at, int kind) {
    int kinds[8];
    kinds[2] = 0;
    kinds[at] = kind;
    switch (kinds[2]) {
    case 0: say("a\n", 2); return 10;
    case 1: say("b\n", 2); return 21;
    case 2: say("c\n", 2); return 32;
    case 3: say("d\n", 2); return 43;
    case 4: say("e\n", 2); return 54;
    case 5: say("f\n", 2); return 65;
    case 6: say("g\n", 2); return 76;
    case 7: say("h\n", 2); return 87;
    case 8: say("i\n", 2); return 98;
    case 9: say("j\n", 2); return 109;
    case 10: say("k\n", 2); return 120;
    case 11: say("l\n", 2); return 131;
    case 12: say("m\n", 2); return 142;
    case 13: say("n\n", 2); return 153;
    default: return 99;
    }
}
// Stored between the two returns of setjmp.
static jump_buffer frame_place;
__attribute__((noinline)) static long twice(int kind) {
    volatile int now = 0;
    if (!my_setjmp(frame_place)) {
        now = kind;
        my_longjmp(frame_place, 1);
    }
    switch (now) {
    case 0: say("a\n", 2); return 10;
    case 1: say("b\n", 2); return 21;
    case 2: say("c\n", 2); return 32;
    case 3: say("d\n", 2); return 43;
    case 4: say("e\n", 2); return 54;
    case 5: say("f\n", 2); return 65;
    case 6: say("g\n", 2); return 76;
    case 7: say("h\n", 2); return 87;
    case 8: say("i\n", 2); return 98;
    case 9: say("j\n", 2); return 109;
    case 10: say("k\n", 2); return 120;
    case 11: say("l\n", 2); return 131;
    case 12: say("m\n", 2); return 142;
    case 13: say("n\n", 2); return 153;
    default: return 99;
    }
}

void more(void);
void unwound(void);
void pairs(void);
void cases(void) {
    pairs();
    more();
    unwound();
    for (volatile int which = -5; which <= 1; ++which)
        number("below", below(which));
    static const unsigned char kept[] = {1, 1, 2, 3, 2, 0}, past[] = {1, 7, 0};
    number("kept", kept_table(kept));
    number("past", kept_table(past));
    static volatile long none = 0;
    number("far", far_numbers(none));
    static const unsigned char turns[] = {0, 1, 2, 3, 1, 9}, steps[] = {1, 0, 1, 1, 1, 0, 9, 9, 9},
                               code[] = {1, 2, 3, 2, 1, 0};
    number("next", next_place(3));
    number("rotated", rotated(turns, 1));
    number("moved", moved(none) * 1000 + moved(1));
    number("goes", goes(steps, 5));
    number("runs", runs(code));
    number("stale", stale(none, 0, 5, 1));
    number("picked", stale(1, 0, 5, 1) * 10000 + stale(1, 1, 5, 1) * 100 + stale(1, 3, 5, 1));
    number("of few", of_few((u64)none) * 10000 + of_few(1) * 100 + of_few(2));
    number("of bytes", of_bytes("ab12 c!", 7) * 10 + of_bytes("", 0));
    number("over a run", kept_over_a_run(none) * 100 + kept_over_a_run(4));
    number("gcc switch",
           gcc_switch(none, 0) * 1000000 + gcc_switch(1, none) * 10000 + gcc_switch(1, 1) * 100 +
               gcc_switch(1, 2));
    number("across", across(1, 2, 3, 4.5));
    number("levels", levels(5, 3));
    number("levels-top", levels(5, 5));
    number("levels-bottom", levels(5, 0));
    number("again", again(5));
    number("two-places", two_places(9));
    number("with a mask", with_mask(2, 5, 1));
    number("without", with_mask(2, 5, 0));
    number("filled", filled(9));
    number("bounded", bounded(1, 12));
    number("indexed", indexed(2, 11));
    number("twice", twice(8));
}

/* An interpreter's loop: each operation jumps to the next one's code through a table of addresses
 * in the data. */
__attribute__((noinline)) static long run(const unsigned char* code, long value) {
    static const void* const table[] = {&&stop, &&add, &&twice, &&less, &&call};
    long kept = value * 3;
#define NEXT goto* table[*code++]
    NEXT;
add:
    value += *code++;
    NEXT;
twice:
    value *= 2;
    NEXT;
less:
    value -= kept;
    NEXT;
call:
    number("inside", value);
    NEXT;
stop:
    return value + kept;
}

/* A call through a register that is the last thing done, to another function and to itself. */
static long (*volatile down)(long, long);
__attribute__((noinline)) static long count(long n, long sum) {
    if (n == 0)
        return sum;
    return down(n - 1, sum + n);
}

void more(void) {
    static const unsigned char code[] = {1, 5, 2, 4, 3, 1, 9, 4, 2, 0};
    number("threaded", run(code, 10));
    down = count;
    number("tails", count(100, 0));
}

/* The ways out that go to another activation or return, as they are told. */
int my_unwound(u64* buffer, long value, long goes);
int my_unwound_before(u64* buffer, long value, long goes);
__attribute__((noinline)) static long beneath(int (*out)(u64*, long, long), u64* buffer, long n) {
    if (n == 0)
        return out(buffer, 20, 0) + out(buffer, 3, 1);
    return beneath(out, buffer, n - 1) + 1;
}
void unwound(void) {
    int (*const ways[2])(u64*, long, long) = {my_unwound, my_unwound_before};
    for (int i = 0; i < 2; ++i) {
        jump_buffer buffer;
        volatile long returned = 0;
        const long kept = sink + 11;
        const int with = my_setjmp(buffer);
        if (with == 0) {
            returned = ways[i](buffer, 5, 0);
            number("not here", beneath(ways[i], buffer, 4));
        }
        number("unwound", kept * 100 + returned * 10 + with);
    }
}

/* 16 bytes changed as one, by exclusive pairs and by compare-and-swap of pairs. */
typedef unsigned __int128 u128;
static u128 cell __attribute__((aligned(16)));

#define TRY(name, attribute)                                                                       \
    __attribute__((noinline)) attribute static long name(long rounds) {                            \
        long taken = 0;                                                                            \
        for (long i = 0; i < rounds; ++i) {                                                        \
            u128 seen = __atomic_load_n(&cell, __ATOMIC_RELAXED), made;                            \
            made = seen + ((u128)1 << 64) + 3;                                                     \
            u128 wrong = seen + 1;                                                                 \
            taken += !__atomic_compare_exchange_n(&cell, &wrong, made, 0, __ATOMIC_SEQ_CST,        \
                                                  __ATOMIC_SEQ_CST);                               \
            taken += __atomic_compare_exchange_n(&cell, &seen, made, 0, __ATOMIC_SEQ_CST,          \
                                                 __ATOMIC_SEQ_CST);                                \
        }                                                                                          \
        return taken;                                                                              \
    }
TRY(by_exclusives, )
TRY(by_swaps, __attribute__((target("lse"))))

void pairs(void) {
    cell = 5;
    number("exclusives", by_exclusives(10));
    number("low", (long)cell);
    number("high", (long)(cell >> 64));
    number("swaps", by_swaps(10));
    number("low", (long)cell);
    number("high", (long)(cell >> 64));
}
