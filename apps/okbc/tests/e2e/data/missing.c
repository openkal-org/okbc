// A program with one path that holds an instruction okbc does not read, of SM3: the output is held
// back.
volatile int has_sm3;

void _start(void) {
    if (has_sm3)
        __asm__(".arch armv8.2-a+sm4\n sm3ss1 v0.4s, v1.4s, v2.4s, v3.4s");
}
