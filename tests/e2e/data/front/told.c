// A program that computes, calling nothing, and is asked for something meanwhile: what its C
// library runs then is run at the next turn of a loop. That it is asked is said by what it writes:
// "ask".
typedef unsigned long u64;
long write(int fd, const void* bytes, u64 count);
int run_apart(void (*function)(void*), void* argument);
void on_asked(void (*function)(void));
int kal_space_start(void (*entry)(void*), void* argument, void* stack, u64* out);

__asm__(".include \"jump.s\"");
int my_setjmp(u64* buffer) __attribute__((returns_twice));
void my_longjmp(u64* buffer, int value) __attribute__((noreturn));

#define SAY(text) write(1, text, sizeof text - 1)
static void number(const char* name, u64 length, long value) {
    char line[40];
    int n = 0;
    for (u64 i = 0; i < length; ++i)
        line[n++] = name[i];
    line[n++] = ' ';
    if (value >= 10)
        line[n++] = (char)('0' + value / 10 % 10);
    line[n++] = (char)('0' + value % 10);
    line[n++] = '\n';
    write(1, line, (u64)n);
}
#define NUMBER(name, value) number(name, sizeof name - 1, value)

static volatile int told;
static volatile int table[64];  // so that the loops over it stay loops
static u64 away[24];

static void tells(void) {
    ++told;
    NUMBER("told", told);
}
static void leaves(void) {
    my_longjmp(away, 5);
}
// No copy of the program is begun from here: the loop beneath could not be gone back to in it.
static void copies(void) {
    u64 stack[64], out = 0;
    NUMBER("a copy", kal_space_start((void (*)(void*))0, 0, stack + 64, &out));
    ++told;
}

// Works on, a loop in a loop, until it was told, or long enough: how much came out is the same.
__attribute__((noinline)) static long computes(int until) {
    long sum = 0;
    for (int round = 0; round < 2000000 && told < until; ++round) {
        sum = 0;
        for (int i = 0; i < 64; ++i)
            sum += table[i];
    }
    return sum;
}
// Waits for it, and does nothing else.
__attribute__((noinline)) static void waits(int until) {
    while (told < until) {}
}
// With values held across it that a call does not keep.
__attribute__((noinline)) static double holds(double a, double b, long c) {
    for (int i = 0; told < 3; ++i)
        for (int k = 0; k < 8; ++k)
            a += table[(i + k) & 63] * 0.0;
    return a * b + (double)c;
}

static void other(void* unused) {
    SAY("ask\n");
    NUMBER("another thread", computes(1));  // it hears nothing: the handlers are the main one's
    NUMBER("told", told);
}

int main(void) {
    for (int i = 0; i < 64; ++i)
        table[i] = i == 7 ? 42 : 0;
    on_asked(tells);
    run_apart(other, 0);
    NUMBER("computes", computes(1));
    SAY("ask\n");
    waits(2);
    SAY("ask\n");
    NUMBER("holds", (long)holds(1.5, 4.0, 3));
    on_asked(leaves);
    const int back = my_setjmp(away);
    if (!back) {
        SAY("ask\n");
        computes(9);
        SAY("not here\n");
    }
    NUMBER("left by", back);
    on_asked(copies);
    SAY("ask\n");
    computes(4);
    NUMBER("told", told);
    return 7;
}
