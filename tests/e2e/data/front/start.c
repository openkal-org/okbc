// What musl's crt1 does, over __libc_start_main as musl states it.
typedef int (*main_function)(int, char**, char**);
_Noreturn void __libc_start_main(main_function, int, char**, void (*)(void), void (*)(void),
                                 void (*)(void));
int main(int, char**, char**);

_Noreturn void start_c(long* stack) {
    __libc_start_main(main, (int)stack[0], (char**)(stack + 1), 0, 0, 0);
}

__asm__(".global _start\n_start:\n mov x29, #0\n mov x30, #0\n mov x0, sp\n and sp, x0, #-16\n b "
        "start_c\n");
