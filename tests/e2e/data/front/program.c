// A program of Linux as musl's compiler makes it: started by __libc_start_main, linked dynamically
// with libc.musl.
long write(int fd, const void* bytes, unsigned long count);
int capget(void* header, void* data);  // no library of the image's has it
int* __errno_location(void);
int atexit(void (*function)(void));  // the C library has only __cxa_atexit
long run_labels(const unsigned char* code);  // of labels.c, whose frames are recorded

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
}

static int add(int a) {
    return a + 1;
}
static int twice(int a) {
    return 2 * a;
}
static int (*volatile operations[2])(int) = {add, twice};  // a function reached through data alone
static const char* kinds(int which) {
    switch (which) {
        case 0:
            return "none";
        case 1:
            return "one";
        case 2:
            return "two";
        case 3:
            return "three";
        case 4:
            return "four";
        case 5:
            return "five";
        default:
            return "many";
    }
}

static void leave(void) {
    say("left\n");
}

int main(int argc, char** argv, char** envp) {
    atexit(leave);
    say("arguments ");
    number(argc);
    for (int i = 1; i < argc; ++i)
        say(" "), say(argv[i]);
    say("\nenvironment ");
    say(envp[0]);
    say("\nthrough data ");
    number(operations[argc % 2](20));
    say("\nswitch ");
    say(kinds(argc));
    unsigned char code[] = {1, 2, 3, 2, 0};
    code[4] = (unsigned char)(argc - 3);
    say("\nlabels ");
    number(run_labels(code));
    const long failed = capget(0, 0);
    say("\nmissing ");
    number(failed == -1 ? *__errno_location() : 0);
    say("\n");
    return 7;
}
