// A program that writes code as it runs, and calls it: into memory it has of openkal.exec, which is
// written, published and only then run.
typedef unsigned long u64;
typedef u64 jump_buffer[24];
int setjmp(u64* buffer) __attribute__((returns_twice));
void longjmp(u64* buffer, int value) __attribute__((noreturn));
void say(const char* text, u64 length);
void kal_exit(int status) __attribute__((noreturn));
long kal_space_start(void (*entry)(void*), void* argument, void* stack_top, u64* child);
void* kal_exec_alloc(u64 size);
int kal_exec_publish(void* region, u64 size);
void kal_exec_free(void* region, u64 size);

static void number(const char* name, long value) {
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

enum { region_size = 65536 };
#define PIECE(name) extern const unsigned name[], name##_end[]
PIECE(sums);
PIECE(halves);
PIECE(calls);
PIECE(gives);
PIECE(goes_on);
PIECE(turns);
PIECE(parts);
PIECE(passes);
PIECE(hands);
PIECE(answers);
extern const unsigned goes_on_there[], hands_there[];
extern void receives(void);

// Before code that was written anew is run, a processor is asked to forget what it has of it.
static void forgotten(void* from, u64 size) {
    for (char* at = from; at < (char*)from + size; at += 64)
        __asm__ volatile("dc cvau, %0\n dsb ish\n ic ivau, %0\n dsb ish\n isb" : : "r"(at) : "memory");
}
#ifdef NATIVE
void writable(void* region, u64 size);
static void flushed(void* from, u64 size) {
    forgotten(from, size), kal_exec_publish(from, size);
}
#else  // what runs here is a module of the code, and the memory is written as any
static void writable(void* region, u64 size) {
    (void)region, (void)size;
}
static void flushed(void* from, u64 size) {
    forgotten(from, size);
}
#endif

static unsigned* put(unsigned* at, const unsigned* from, const unsigned* to) {
    unsigned* const begin = at;
    while (from != to)
        *at++ = *from++;
    return begin;
}
#define PUT(at, name) put(at, name, name##_end)
static void publish(unsigned* region) {
    if (kal_exec_publish(region, region_size))
        number("not published", 1), kal_exit(3);
}

struct gives {
    unsigned code[4];
    void (*to)(void);
    long beside;
};
__attribute__((used, noinline)) long received(long value, long beside) {
    return value * 100 + beside;
}

static long doubled(long value) {
    return value * 2;
}

static jump_buffer resume_at;
static char entry_stack[4096] __attribute__((aligned(16)));
static void begin(void* unused) {
    (void)unused;
    longjmp(resume_at, 1);
}
static long copied(long value) {
    u64 child = 0;
    if (setjmp(resume_at))
        return value;
    kal_space_start(begin, 0, entry_stack + sizeof entry_stack, &child);
    return value + 1;
}
static long gone(long value) {
    longjmp(resume_at, (int)value);
}
static long (*down)(long);
static long deep(long levels) {
    return levels ? down(levels - 1) : 5;
}

typedef long function(long, long);
void cases(void) {
    unsigned* const one = kal_exec_alloc(region_size);
    if (!one)
        number("no memory", 0), kal_exit(5);
    // Apart, so that what lies between is no code; and what is called later is there already.
    function* const sum = (function*)PUT(one + 100, sums);
    double (*const half)(double, long) = (double (*)(double, long))PUT(one + 900, halves);
    unsigned* const called = PUT(one + 2000, calls);
    *(long (**)(long))(called + (calls_end - calls) - 2) = doubled;
    struct gives* const first = (struct gives*)PUT(one + 3000, gives);
    struct gives* const second = (struct gives*)PUT(one + 3100, gives);
    first->to = receives, first->beside = 7;
    second->to = receives, second->beside = 8;
    function* const on = (function*)PUT(one + 4000, goes_on);
    function* const turning = (function*)PUT(one + 5000, turns);
    function* const parted = (function*)PUT(one + 6000, parts);
    publish(one);

    number("sum", sum(3, 4));
    number("half", (long)(half(2.5, 10) * 8));
    number("sum", sum(10, 90));
    number("calls", ((long (*)(long))called)(5));
    for (int i = 0; i < 2; ++i) {
        number("one", ((long (*)(long))first)(i));
        number("other", ((long (*)(long))second)(i));
    }
    number("goes on", on(30, (long)(one + 4000 + (goes_on_there - goes_on))));
    number("turns", turning(100000, 0));
    number("parts", parted(5, 0));

    // A second piece of memory: through what is written there a copy of the program is made, an
    // activation is left, and calls go deep.
    unsigned* const two = kal_exec_alloc(region_size);
    unsigned* const copies = PUT(two, calls);
    *(long (**)(long))(copies + (calls_end - calls) - 2) = copied;
    unsigned* const leaves = PUT(two + 500, calls);
    *(long (**)(long))(leaves + (calls_end - calls) - 2) = gone;
    unsigned* const passing = PUT(two + 1000, passes);
    *(long (**)(long))(passing + (passes_end - passes) - 2) = deep;
    unsigned* const handing = PUT(two + 1500, hands);
    *(long (**)(long))(handing + (hands_end - hands) - 4) = deep;
    *(const unsigned**)(handing + (hands_end - hands) - 2) = handing + (hands_there - hands);
    down = (long (*)(long))passing;
    publish(two);
    const long which = ((long (*)(long))copies)(4);
    number(which % 2 ? "parent" : "copy", which);
    if (which % 2 == 0)
        kal_exit(0);
    const int back = setjmp(resume_at);
    if (!back)
        ((long (*)(long))leaves)(11);
    number("left with", back);
    number("down", deep(DEEP));
    down = (long (*)(long))handing;
    number("down with more in hand", deep(DEEP));

    // The memory given back, and other code at the same place.
    for (unsigned answer = 41; answer < 44; ++answer) {
        unsigned* const region = kal_exec_alloc(region_size);
        PUT(region, answers)[0] |= answer << 5;
        publish(region);
        number("answers", ((long (*)(void))region)());
        // And once more in the same memory, published again.
        writable(region, region_size);
        region[0] += 100 << 5;
        publish(region);
        number("answers", ((long (*)(void))region)());
        // And as a program does that has memory it may write and run at once.
        writable(region, region_size);
        region[0] += 100 << 5;
        flushed(region, 4);
        number("answers", ((long (*)(void))region)());
        kal_exec_free(region, region_size);
    }
}
