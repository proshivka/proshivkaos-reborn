// pkg: name=fib version=1.0.0 desc="Fibonacci calculator"
#include "app_api.h"

static int parse_int(const char *s) {
    int v = 0;
    for (int i = 0; s[i] >= '0' && s[i] <= '9'; i++) {
        v = v * 10 + (s[i] - '0');
    }
    return v;
}

static void print_int(int v) {
    char buf[16];
    int i = 0;
    if (v == 0) { app_putc('0'); return; }
    while (v > 0 && i < 16) {
        buf[i++] = (char)('0' + (v % 10));
        v /= 10;
    }
    while (i > 0) app_putc(buf[--i]);
}

int fib(int n) {
    if (n <= 1) return n;
    return fib(n - 1) + fib(n - 2);
}

int main(int argc, char **argv) {
    int n = argc > 1 ? parse_int(argv[1]) : 10;
    if (n > 25) n = 25;
    app_print("fib(");
    print_int(n);
    app_print(") = ");
    print_int(fib(n));
    app_putc('\n');
    return 0;
}
