// A library's variable at an offset from the thread pointer that stands in a word of the library:
// the initial-exec form, as an allocator is built that is asked for memory before all else.
static __thread long early = 3;
static __thread volatile char other[200] __attribute__((aligned(128)));

long advance(long by) {
    other[by] = 1;
    return (early += by) * 10 + ((unsigned long)other & 127);
}
