// The loader's names where the library is linked in.
struct oki_image;
typedef unsigned long u64;
#define NAMES(X) X(many) X(floats) X(vectors) X(wide) X(switched) X(comes_back) X(copies) X(swapped) X(table) X(forth) X(leaves) X(policies) X(steps)
#define DECLARE(name) extern char name[];
NAMES(DECLARE)
static int same(const char* one, const char* other) {
    while (*one && *one == *other)
        ++one, ++other;
    return *one == *other;
}
void* oki_symbol(struct oki_image* image, const char* name) {
    (void)image;
#define FIND(each) if (same(name, #each)) return each;
    NAMES(FIND)
    return 0;
}
extern void (*const __init_array_start[])(void) __attribute__((visibility("hidden")));
extern void (*const __init_array_end[])(void) __attribute__((visibility("hidden")));
extern void (*const __fini_array_start[])(void) __attribute__((visibility("hidden")));
extern void (*const __fini_array_end[])(void) __attribute__((visibility("hidden")));
int oki_open(const char* name, unsigned flags, struct oki_image** out, char* why, u64 size) {
    (void)name, (void)flags, (void)why, (void)size, (void)out;
    for (void (*const* each)(void) = __init_array_start; each != __init_array_end; ++each)
        (*each)();
    return 0;
}
void oki_close(struct oki_image* image) {
    (void)image;
    for (void (*const* each)(void) = __fini_array_end; each != __fini_array_start;)
        (*--each)();
}
