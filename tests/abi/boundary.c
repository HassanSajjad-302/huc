#include <stdarg.h>
#include <stdbool.h>

struct Mixed {
    int n;
    double x;
};
struct Big {
    long a;
    long b;
    long c;
};
extern int public_sum(signed char, unsigned short, bool);

signed char roundtrip(signed char x, unsigned short y, bool b) {
    return y == 60000 && b ? x + 1 : 0;
}

struct Mixed changed(struct Mixed m) {
    return (struct Mixed){-m.n, m.x + 0.75};
}

struct Big exchange(struct Big input) {
    return (struct Big){input.c, input.b, input.a};
}

int varargs(int n, ...) {
    va_list args;
    va_start(args, n);
    int a = va_arg(args, int);
    double b = va_arg(args, double);
    int c = va_arg(args, int);
    va_end(args);
    return n == 3 && a == -112 && b == 1.5 && c == 65530 ? 42 : 0;
}

int callback(int (*call)(signed char, unsigned short, bool)) {
    return call(-104, 60000, true);
}

int via_export(void) {
    return public_sum(-104, 60000, true);
}
