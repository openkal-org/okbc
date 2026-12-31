// The library's variables from the program's first thread and from another, one after the other:
// each begins with what the library gives it, and keeps what it wrote.
long write(int fd, const void* bytes, unsigned long count);
int run_apart(void (*function)(void*), void* argument);  // the C library's: a thread, waited for
long bump(long by);                                      // of kept.c
long* counted_at(void);
long registers_kept(void);
long switched(unsigned long which);

static void say(const char* text) {
    unsigned long length = 0;
    while (text[length])
        ++length;
    write(1, text, length);
}
static void number(long value) {
    char digits[24];
    int at = sizeof digits;
    do
        digits[--at] = (char)('0' + value % 10), value /= 10;
    while (value);
    write(1, digits + at, sizeof digits - at);
    say("\n");
}

static long* there;
static void other(void* by) {
    number(bump((long)by));
    number(bump((long)by));
    there = counted_at();
}

int main(void) {
    number(bump(1));
    if (run_apart(other, (void*)2))
        return 1;
    number(bump(3));
    say(there == counted_at() ? "one place\n" : "two places\n");
    say("registers ");
    number(registers_kept());
    say("switched ");
    number(switched(0) + switched(1) + switched(2) + switched(3));
    return 7;
}
