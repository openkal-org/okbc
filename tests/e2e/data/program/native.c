static long call(long number, long a, long b, long c) {
    register long x8 __asm__("x8") = number;
    register long x0 __asm__("x0") = a;
    register long x1 __asm__("x1") = b;
    register long x2 __asm__("x2") = c;
    __asm__ volatile("svc #0" : "+r"(x0) : "r"(x8), "r"(x1), "r"(x2) : "memory");
    return x0;
}
void say(const char* text, unsigned long length) {
    call(64, 1, (long)text, (long)length);
}
void kal_exit(int status) {
    call(93, status, 0, 0);
}
/* A copy of the program that begins at `entry`: a process, waited for before the caller goes on. */
long kal_space_start(void (*entry)(void*), void* argument, void* stack_top, unsigned long* child) {
    (void)stack_top, (void)child;
    if (call(220, 17 /* SIGCHLD */, 0, 0) == 0)
        entry(argument), call(93, 120, 0, 0);
    register long x8 __asm__("x8") = 260, x0 __asm__("x0") = -1, x1 __asm__("x1") = 0,
                     x2 __asm__("x2") = 0, x3 __asm__("x3") = 0;
    __asm__ volatile("svc #0" : "+r"(x0) : "r"(x8), "r"(x1), "r"(x2), "r"(x3) : "memory");
    return 0;
}
void cases(void);
void _start(void) {
    cases();
    call(93, 0, 0, 0);
}
