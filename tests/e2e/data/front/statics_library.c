// What the test's C library has beside, for a program that is linked statically.
typedef unsigned long u64;
struct kal_task {
    u64 h;
};
int kal_task_start(void (*entry)(void*), void* argument, struct kal_task* out);
u64 kal_task_current(void);
int kal_space_start(void (*entry)(void*), void* argument, void* stack, u64* out);
_Noreturn void kal_exit(int status);
long write(int fd, const void* bytes, u64 count);
void end_thread(void);  // of threads.c

__asm__(".include \"jump.s\"");
int my_setjmp(u64* buffer) __attribute__((returns_twice));
void my_longjmp(u64* buffer, int value) __attribute__((noreturn));

static u64 sixteen[2] = {3, 4};
u64 getauxval(u64 tag) {
    return tag == 6 ? 4096 : tag == 25 ? (u64)sixteen : 0;
}

static struct {
    void* (*function)(void*);
    void* argument;
} asked;
static u64 ends_at[24];
static void begin(void* unused) {
    if (!my_setjmp(ends_at))
        asked.function(asked.argument);
    end_thread();
}
int pthread_create(void** out, const void* how, void* (*function)(void*), void* argument) {
    struct kal_task task;
    asked.function = function, asked.argument = argument;
    const int failed = kal_task_start(begin, 0, &task);
    *out = (void*)task.h;
    return failed;
}
int pthread_detach(void* thread) {
    return 0;
}
_Noreturn void pthread_exit(void* value) {
    // It is on a stack of this library's, whatever the thread gave up.
    write(1, "a thread ends\n", 14);
    my_longjmp(ends_at, 1);
}

static u64 resume_at[24];
static char entry_stack[4096] __attribute__((aligned(16)));
static void comes_back(void* unused) {
    my_longjmp(resume_at, 1);
}
static long copies(void) {
    u64 child = 0;
    if (my_setjmp(resume_at))
        return 0;
    return kal_space_start(comes_back, 0, entry_stack + sizeof entry_stack, &child) ? -1 : 77;
}

long answers(long number, const long* given) {
    switch (number) {
        case 94:
            kal_exit((int)given[0]);
        case 98:
            return 0;
        case 178:
            return (long)kal_task_current();
        case 215:
            write(1, given[1] == 16384 ? "given up\n" : "given up wrongly\n",
                  given[1] == 16384 ? 9 : 17);
            return 0;
        case 220:
            return given[0] == 17 && !given[1] ? copies() : -1;
        default:
            return -1;
    }
}
