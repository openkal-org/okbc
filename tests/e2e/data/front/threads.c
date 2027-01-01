// What the test's C library has of threads, over openkal's: a second thread, and keys, by which a
// thread's variables are kept. The two threads of the test never run at one time. With it what a
// program asks of a system by itself: its calls and the time.
typedef unsigned long kal_uintptr;
struct kal_task {
    kal_uintptr h;
};
int kal_task_start(void (*entry)(void*), void* argument, struct kal_task* out);
int kal_task_join(struct kal_task task);
kal_uintptr kal_task_current(void);

static kal_uintptr first;
static void* values[2][8];
static void (*ends[8])(void*);
static unsigned keys;
static void** held(unsigned key) {
    const kal_uintptr here = kal_task_current();
    if (!first)
        first = here;
    return &values[here != first][key];
}
int pthread_once(int* once, void (*function)(void)) {
    if (!*once)
        *once = 1, function();
    return 0;
}
int pthread_key_create(unsigned* key, void (*destructor)(void*)) {
    *key = keys, ends[keys++] = destructor;
    return 0;
}
void* pthread_getspecific(unsigned key) {
    return *held(key);
}
int pthread_setspecific(unsigned key, const void* value) {
    *held(key) = (void*)value;
    return 0;
}
// As musl ends a thread: what it has under the keys is handed to their destructors, once more
// where one of them keeps something again, four times at most.
void end_thread(void) {
    for (int round = 0; round < 4; ++round) {
        int any = 0;
        for (unsigned key = 0; key < keys; ++key) {
            void* const value = *held(key);
            *held(key) = 0;
            if (value && ends[key])
                any = 1, ends[key](value);
        }
        if (!any)
            return;
    }
}
struct apart {
    void (*function)(void*);
    void* argument;
};
static void begin_thread(void* of) {
    const struct apart* const asked = of;
    asked->function(asked->argument);
    end_thread();
}
int run_apart(void (*function)(void*), void* argument) {
    struct apart asked = {function, argument};
    struct kal_task task;
    const int failed = kal_task_start(begin_thread, &asked, &task);
    return failed ? failed : kal_task_join(task);
}

// What the program is to run where it is asked for something: a C library does at a system call,
// and this is the one that a translation makes for it.
static void (*asked_for)(void);
void on_asked(void (*function)(void)) {
    asked_for = function;
}
int getppid(void) {
    if (asked_for)
        asked_for();
    return 1;
}

// `write` is the one system call there is, but for those of statics_library.c.
long write(int fd, const void* bytes, unsigned long count);
__attribute__((weak, visibility("hidden"))) long answers(long number, const long* given) {
    return -1;
}
int* __errno_location(void);
long syscall(long number, ...) {
    __builtin_va_list rest;
    __builtin_va_start(rest, number);
    long given[6];
    for (int i = 0; i < 6; ++i)
        given[i] = __builtin_va_arg(rest, long);
    __builtin_va_end(rest);
    if (number == 64)
        return write((int)given[0], (const void*)given[1], (unsigned long)given[2]);
    const long answer = answers(number, given);
    if (answer == -1)
        *__errno_location() = 38;  // ENOSYS
    return answer;
}

long kal_time_monotonic(void);
long now(void) {
    return kal_time_monotonic();
}

// `pthread_atfork` is each image's own; the library has what it is made of.
static const void* registered;
int __register_atfork(void (*before)(void), void (*here)(void), void (*there)(void),
                      const void* image) {
    registered = image;
    return image ? 0 : 22;
}
