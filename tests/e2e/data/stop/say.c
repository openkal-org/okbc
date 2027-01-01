typedef unsigned long kal_uintptr;
struct kal_stream {
    kal_uintptr h;
};
struct kal_stream kal_stdout(void);
long kal_stream_write(struct kal_stream s, const void* buf, kal_uintptr len);
void say(const char* text, unsigned long length) {
    kal_stream_write(kal_stdout(), text, length);
}
