// The places of far.s's switch, gone to one after another.
typedef unsigned long u64;
void say(const char* text, u64 length);
long far_switch(int which);

void cases(void) {
    for (volatile int which = -1; which <= 3; ++which) {
        const long value = far_switch(which);
        char line[] = "far ?? \n";
        line[4] = value < 0 ? '-' : (char)('0' + value / 10);
        line[5] = value < 0 ? '1' : (char)('0' + value % 10);
        say(line, sizeof line - 1);
    }
}
