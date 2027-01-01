/* Functions that keep no calling convention, as a compiler's outliner makes them: the same runs of
 * instructions in several functions, moved into functions of their own. Built with the outliner
 * (-Oz), and with those of hand-written assembly beside them, called from here through a caller in
 * assembly. */
typedef unsigned long u64;
void say(const char* text, u64 length);
void kal_exit(int status) __attribute__((noreturn));
long shapes(long a, long b);
long handed(long a, long b);
long unreached(long a);
long outlined(long a);
long probed(long a);
/* Is never called with what it goes on from: the compiler of its callers knew, and the one that
 * reads them does not. */
volatile int may_end;
__attribute__((noinline, used)) void ends(const char* why) {
    if (may_end)
        say(why, 1);
}

u64 __stack_chk_guard = 0x1234567812345678;
__attribute__((noreturn)) void __stack_chk_fail(void) {
    say("an array of its own written beyond\n", 36);
    kal_exit(70);
}

static void number(const char* name, long value) {
    char line[64];
    int n = 0;
    while (*name)
        line[n++] = *name++;
    line[n++] = ' ';
    u64 rest = value < 0 ? (u64)-value : (u64)value;
    if (value < 0)
        line[n++] = '-';
    char digits[24];
    int d = 0;
    do
        digits[d++] = (char)('0' + rest % 10), rest /= 10;
    while (rest);
    while (d)
        line[n++] = digits[--d];
    line[n++] = '\n';
    say(line, (u64)n);
}

struct node {
    long a, b, c, d, e;
};
static volatile long total;
__attribute__((noinline)) static long weigh(const long* of, int count) {
    long out = 0;
    for (int i = 0; i < count; ++i)
        out = out * 31 + of[i];
    return out;
}

/* Several functions that do much the same in the same order, with arrays of their own. */
__attribute__((noinline)) static long one(struct node* n, long k) {
    long mine[6] = {n->a + k, n->b * 3, n->c ^ k, n->d >> 2, n->e - 7, k * k};
    n->a += weigh(mine, 6) & 1023;
    n->b ^= n->a >> 3;
    if (n->c > 5)
        n->d += n->b;
    return weigh(mine, 6) + n->d;
}
__attribute__((noinline)) static long two(struct node* n, long k) {
    long mine[6] = {n->a + k, n->b * 3, n->c ^ k, n->d >> 2, n->e - 7, k * 5};
    n->b += weigh(mine, 6) & 1023;
    n->c ^= n->b >> 3;
    if (n->d > 5)
        n->e += n->c;
    return weigh(mine, 6) + n->e;
}
__attribute__((noinline)) static long three(struct node* n, long k) {
    long mine[6] = {n->a + k, n->b * 3, n->c ^ k, n->d >> 2, n->e - 7, k * 9};
    n->c += weigh(mine, 6) & 1023;
    n->d ^= n->c >> 3;
    if (n->e > 5)
        n->a += n->d;
    return weigh(mine, 6) + n->a;
}
__attribute__((noinline)) static long four(struct node* n, long k) {
    long mine[6] = {n->a + k, n->b * 3, n->c ^ k, n->d >> 2, n->e - 7, k * 11};
    n->d += weigh(mine, 6) & 1023;
    n->e ^= n->d >> 3;
    if (n->a > 5)
        n->b += n->e;
    return weigh(mine, 6) + n->b;
}

void cases(void) {
    struct node n = {1, 2, 3, 4, 5};
    long (*volatile made[4])(struct node*, long) = {one, two, three, four};
    for (int i = 0; i < 16; ++i)
        total += made[i % 4](&n, i);
    number("outlined", total);
    number("node", n.a * 3 + n.b * 5 + n.c * 7 + n.d * 11 + n.e * 13);
    for (long i = 0; i < 4; ++i)
        number("shapes", shapes(i * 7 + 3, i + 4));
    for (long i = 0; i < 4; ++i)
        number("handed", handed(i * 9 + 1, i * 4 + 2));
    number("behind", unreached(5) * 1000 + unreached(-2));
    number("a page at a time", outlined(7));
    number("and in place", probed(probed(1)) * 10 + probed(0));
}
