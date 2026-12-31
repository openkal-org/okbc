// What the test's C library has of threads, over openkal's: a second thread, and keys, by which a
// thread's variables are kept. The two threads of the test never run at one time.
typedef unsigned long kal_uintptr;
struct kal_task {
    kal_uintptr h;
};
int kal_task_start(void (*entry)(void*), void* argument, struct kal_task* out);
int kal_task_join(struct kal_task task);
kal_uintptr kal_task_current(void);

static kal_uintptr first;
static void* values[2][4];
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
    *key = ++keys;  // not 0, which the word holds before
    return 0;
}
void* pthread_getspecific(unsigned key) {
    return *held(key);
}
int pthread_setspecific(unsigned key, const void* value) {
    *held(key) = (void*)value;
    return 0;
}
static _Alignas(16) char room[4096];
static unsigned long used;
void* calloc(unsigned long count, unsigned long size) {
    void* out = room + used;
    used += (count * size + 15) & ~15ul;
    return used <= sizeof room ? out : 0;
}
void* memcpy(void* to, const void* from, unsigned long count) {
    for (unsigned long i = 0; i < count; ++i)
        ((char*)to)[i] = ((const char*)from)[i];
    return to;
}
void free(void* of) {}
int run_apart(void (*function)(void*), void* argument) {
    struct kal_task task;
    const int failed = kal_task_start(function, argument, &task);
    return failed ? failed : kal_task_join(task);
}
