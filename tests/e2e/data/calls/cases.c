// A call through an address reaches the function that begins there, and nothing else is called.
static volatile long one = 1;

long first(void) {
    return 10 + one;
}
long second(void) {
    return 20 + one;
}
long call_it(long (*function)(void)) {
    return function() + one;
}
void* first_at(void) {
    return (void*)first;
}
void* second_at(void) {
    return (void*)second;
}
void _start(void) {}
