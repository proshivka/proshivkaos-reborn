#include "hal.h"
#include <stdio.h>
#include <stdlib.h>

void hal_panic(const char *msg) {
    fprintf(stderr, "unexpected panic: %s\n", msg ? msg : "(null)");
    abort();
}

#define CHECK(x) do { if (!(x)) { \
    fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #x); return 1; \
} } while (0)

int main(void) {
    hal_mem_init();
    CHECK(hal_mem_used() == 0);

    void *a = hal_mem_try_alloc(1000);
    void *b = hal_mem_try_alloc(2000);
    void *c = hal_mem_try_alloc(3000);
    CHECK(a && b && c);
    CHECK(((uintptr_t)a & 15u) == 0);
    CHECK(((uintptr_t)b & 15u) == 0);
    CHECK(((uintptr_t)c & 15u) == 0);
    CHECK(hal_mem_used() >= 6000);

    hal_mem_free(b);
    void *d = hal_mem_try_alloc(1500);
    CHECK(d == b); /* повторное использование освобождённого блока */
    hal_mem_free(d);
    hal_mem_free(a);
    hal_mem_free(c);
    CHECK(hal_mem_used() == 0);

    /* После coalesce весь heap снова должен помещаться одним блоком. */
    void *large = hal_mem_try_alloc(4u * 1024u * 1024u - 128u);
    CHECK(large != 0);
    hal_mem_free(large);
    CHECK(hal_mem_used() == 0);

    /* Некорректное и повторное освобождение не портит список блоков. */
    hal_mem_free(large);
    CHECK(hal_mem_try_alloc(4096) != 0);

    puts("HAL heap tests: ALL OK");
    return 0;
}
