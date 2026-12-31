typedef unsigned long kal_uintptr;
struct kal_stream {
    kal_uintptr h;
};
struct kal_stream kal_stdout(void);
long kal_stream_write(struct kal_stream s, const void* buf, kal_uintptr len);
void say(const char* text, unsigned long length) {
    kal_stream_write(kal_stdout(), text, length);
}
#ifdef CAN_COPY  // the image imports what begins a copy of the program, and is translated as one
                 // that can
long kal_space_start(void (*)(void*), void*, void*, unsigned long*);
__attribute__((used,
               visibility("default"))) long (*const can_copy)(void (*)(void*), void*, void*,
                                                              unsigned long*) = kal_space_start;
#endif
void cases(void);
int _start(void) {
    cases();
    return 0;
}
