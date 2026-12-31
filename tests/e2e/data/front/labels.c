// A loop that goes by a table of its labels kept in data, as an interpreter does, with what it
// holds in registers a call keeps. It is compiled with its frames recorded: what the table points
// at are places of the function, not functions.
static long plus(long one, long other) {
    return one + other;
}
static long less_of(long one, long other) {
    return one - other;
}
static long (*volatile operations[2])(long, long) = {plus, less_of};

long run_labels(const unsigned char* code) {
    static const void* const table[] = {&&stop, &&add, &&twice, &&less};
    long value = 1, turns = 0, sum = 0;
    goto* table[*code++];
add:
    value = operations[0](value, 3), ++turns, sum += value;
    goto* table[*code++];
twice:
    value = operations[0](value, value), ++turns, sum += value;
    goto* table[*code++];
less:
    value = operations[1](value, 1), ++turns, sum += value;
    goto* table[*code++];
stop:
    return value * 10000 + turns * 1000 + sum;
}
