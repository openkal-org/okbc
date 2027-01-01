// openkal.exec as Linux has it, for the same program on a processor.
typedef unsigned long u64;
static long call(long number, long a, long b, long c, long d, long e, long f) {
    register long x8 __asm__("x8") = number, x0 __asm__("x0") = a, x1 __asm__("x1") = b,
                     x2 __asm__("x2") = c, x3 __asm__("x3") = d, x4 __asm__("x4") = e,
                     x5 __asm__("x5") = f;
    __asm__ volatile("svc #0" : "+r"(x0) : "r"(x8), "r"(x1), "r"(x2), "r"(x3), "r"(x4), "r"(x5) : "memory");
    return x0;
}
enum { map = 222, protect = 226, unmap = 215, reads = 1, writes = 2, runs = 4, own = 2, no_file = 32 };
void* kal_exec_alloc(u64 size) {
    return (void*)call(map, 0, (long)size, reads | writes, own | no_file, -1, 0);
}
int kal_exec_publish(void* region, u64 size) {
    for (char* at = region; at < (char*)region + size; at += 16)
        __asm__ volatile("dc cvau, %0\n dsb ish\n ic ivau, %0\n dsb ish\n isb" : : "r"(at) : "memory");
    return call(protect, (long)region, (long)size, reads | runs, 0, 0, 0) != 0;
}
void writable(void* region, u64 size) {
    call(protect, (long)region, (long)size, reads | writes, 0, 0, 0);
}
void kal_exec_free(void* region, u64 size) {
    call(unmap, (long)region, (long)size, 0, 0, 0, 0);
}
