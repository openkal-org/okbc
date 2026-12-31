// The names of musl the program imports, to link it with: the image needs libokrt in its place.
void __libc_start_main(void) {}
long write(int fd, const void* bytes, unsigned long count) {
    return 0;
}
int capget(void* header, void* data) {
    return 0;
}
int* __errno_location(void) {
    return 0;
}
void exit(int status) {}
int atexit(void (*function)(void)) {
    return 0;
}
