// A library that comes to variables of another one.
extern __thread long shared, begun;

long name_both(long by) {
    shared += by, begun += by;
    return shared * 100 + begun;
}
