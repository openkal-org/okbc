// A program with one path that only a processor with SVE takes: what the command says of it.
volatile int has_sve;

void _start(void) {
    if (has_sve)
        __asm__(".arch_extension sve\n ptrue p0.b");
}
