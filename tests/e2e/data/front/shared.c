// A library whose variables others name: `shared`, which begins as zeros, a program may have room
// of its own for; `begun` begins with a number, and is the library's. Its own code comes to both as
// the compiler has it, and to `early` at an offset that is fixed as it is loaded (early.c).
__thread long shared;
__thread long begun = 9;

long share(long by) {
    return shared += by;
}
long* shared_at(void) {
    return &shared;
}
