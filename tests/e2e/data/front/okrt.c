// A C library for the test, in libokrt's place: the names the program imports, over two of
// openkal's.
typedef unsigned long kal_uintptr;
struct kal_stream {
    kal_uintptr h;
};
struct kal_stream kal_stdout(void);
long kal_stream_write(struct kal_stream stream, const void* bytes, kal_uintptr count);
void kal_exit(int status);

static int errno_value;
int* __errno_location(void) {
    return &errno_value;
}
long write(int fd, const void* bytes, unsigned long count) {
    return kal_stream_write(kal_stdout(), bytes, count);
}
// As musl has it: `atexit` is no name of the library's, what it is made of is.
static void (*last)(void*);
int __cxa_atexit(void (*function)(void*), void* argument, void* object) {
    last = function;
    return 0;
}
void exit(int status) {
    if (last)
        last(0);
    kal_exit(status);
    __builtin_trap();
}

static char program[] = "program", a[] = "a", b[] = "b", variable[] = "K=V";
static char* arguments[] = {program, a, b, 0};
static char* environment[] = {variable, 0};
static int begun;
__attribute__((constructor)) static void begin(void) {
    begun = 1;
}  // the initialisers of a library run before the program's

int okrt_main(int (*main_of)(int, char**, char**)) {
    if (!begun)
        return 125;
    exit(main_of(3, arguments, environment));
    return 0;
}
