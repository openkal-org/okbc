// Ways to compute without an end, each entered by its number: loops that touch no memory and that
// do, that call, by name and through an address, that come back by longjmp, that go from place to
// place in a function, and that wait for a word nobody changes.
typedef unsigned long u64;
typedef u64 jump_buffer[24];
int my_setjmp(u64* buffer) __attribute__((returns_twice));
void my_longjmp(u64* buffer, int value) __attribute__((noreturn));
void say(const char* text, u64 length);

static volatile u64 word;
static u64 plain[64];
static int lock = 1;

__attribute__((noinline)) static u64 mixed(u64 value) {
    __asm__("" : "+r"(value));
    return (value ^ value >> 7) * 0x9e3779b97f4a7c15ul;
}
__attribute__((noinline)) static void leaves(u64* back) {
    my_longjmp(back, 1);
}
static u64 (*volatile through)(u64) = mixed;

static void nothing(void) {
    for (;;)
        __asm__("");
}
static void numbers(void) {
    u64 value = 1;
    for (;;)
        __asm__("" : "+r"(value));
}
static void stores(void) {
    for (;;)
        ++word;
}
static void within_loops(void) {
    for (;;)
        for (int i = 0; i < 64; ++i)
            plain[i] += mixed((u64)i);
}
static void calls(void) {
    for (u64 value = 1;;)
        value = through(value);
}
static void comes_back(void) {
    jump_buffer back;
    my_setjmp(back);
    leaves(back);
}
static void places(void) {
    void* next = &&one;
go:
    __asm__("" : "+r"(next));
    goto* next;
one:
    ++word, next = &&other;
    goto go;
other:
    word += 2, next = &&one;
    goto go;
}
static void waits(void) {
    while (__atomic_exchange_n(&lock, 1, __ATOMIC_ACQUIRE))
        ;
}

static void (*const all[])(void) = {nothing, numbers,    stores, within_loops,
                                    calls,   comes_back, places, waits};
int _start(u64 which) {
    say("", 0);  // it is about to begin
    all[which]();
    return 0;
}
