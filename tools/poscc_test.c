/* tools/poscc_test.c — тест встроенного C-компилятора (apps/poscc.c) на хосте. */
#include "poscc.h"
#include "app_registry.h"
#include "ramfs.h"
#include "hal.h"
#include "hal_time.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Минимальные заглушки HAL для хоста */
void hal_panic(const char *msg) { fprintf(stderr, "PANIC: %s\n", msg); exit(1); }
void hal_thread_yield(void) {}
const char *hal_arch_name(void) { return "HOST"; }
const char *hal_cpu_name(void)  { return "HostCPU"; }
const char *hal_board_name(void){ return "HostBoard"; }
uint64_t hal_time_ms(void) { return 1000u; }
uint64_t hal_time_us(void) { return 1000000u; }
void hal_time_delay_ms(uint32_t ms) { (void)ms; }
void hal_time_rtc(int *y, int *mo, int *d, int *h, int *mi, int *s) {
    if (y) *y = 2026; if (mo) *mo = 12; if (d) *d = 1;
    if (h) *h = 12; if (mi) *mi = 0; if (s) *s = 0;
}

static char g_cap[1024];
static size_t g_cap_len = 0;

static void cap_print(const char *s) {
    size_t n = strlen(s);
    if (g_cap_len + n < sizeof(g_cap)) {
        memcpy(g_cap + g_cap_len, s, n);
        g_cap_len += n;
        g_cap[g_cap_len] = '\0';
    }
}
static void cap_putc(char c) {
    if (g_cap_len + 1 < sizeof(g_cap)) {
        g_cap[g_cap_len++] = c;
        g_cap[g_cap_len] = '\0';
    }
}
static void cap_reset(void) { g_cap_len = 0; g_cap[0] = '\0'; }

int main(void) {
    hal_mem_init();
    ramfs_init();

    pos_console_ops_t ops = {
        .print = cap_print, .putc = cap_putc,
        .getc = 0, .getc_blocking = 0, .clear = 0, .goto_xy = 0,
        .set_color = 0, .reset_color = 0
    };
    app_runtime_set_console(&ops);

    /* 1. Рекурсия, циклы, массивы, указатели, #define, argc/argv, app_print */
    const char *src1 =
        "#include \"app_api.h\"\n"
        "#define BASE 10\n"
        "int fib(int n) {\n"
        "    if (n <= 1) return n;\n"
        "    return fib(n - 1) + fib(n - 2);\n"
        "}\n"
        "int main(int argc, char **argv) {\n"
        "    int sum = 0;\n"
        "    for (int i = 0; i < BASE; i++) {\n"
        "        if (i == 3) continue;\n"
        "        if (i == 7) break;\n"
        "        sum += i;\n"
        "    }\n"
        "    char buf[16];\n"
        "    buf[0] = 'O'; buf[1] = 'K'; buf[2] = 0;\n"
        "    app_print(buf);\n"
        "    if (argc > 1) { app_putc(':'); app_print(argv[1]); }\n"
        "    app_fs_touch(\"/cc_out.txt\");\n"
        "    app_fs_write(\"/cc_out.txt\", \"data123\", 7);\n"
        "    return fib(10) + sum;\n"
        "}\n";

    assert(ramfs_touch("/test1.c") == 0);
    assert(ramfs_write("/test1.c", src1, strlen(src1)) == 0);
    assert(poscc_compile_file("/test1.c", "/test1.pbin") == 0);
    assert(poscc_is_pbin("/test1.pbin") == 1);

    cap_reset();
    char *argv1[] = { "test1.pbin", "argA" };
    int rc = poscc_exec_file("/test1.pbin", 2, argv1);
    /* fib(10)=55, sum=0+1+2+4+5+6=18 -> 73 */
    assert(rc == 73);
    assert(strcmp(g_cap, "OK:argA") == 0);

    char fbuf[16] = {0};
    assert(ramfs_read("/cc_out.txt", 0, fbuf, sizeof(fbuf)) == 7);
    assert(strcmp(fbuf, "data123") == 0);

    /* 2. Прямой запуск cc -r */
    const char *src2 =
        "void app_main(void) { app_print(app_arch_name()); }\n";
    assert(ramfs_touch("/test2.c") == 0);
    assert(ramfs_write("/test2.c", src2, strlen(src2)) == 0);
    cap_reset();
    assert(poscc_compile_and_run("/test2.c", 0, NULL) == 0);
    assert(strcmp(g_cap, "HOST") == 0);

    /* 3. Проверка обработки ошибок компиляции и ВМ */
    const char *bad_src = "int main(void) { return unknown_var; }\n";
    assert(ramfs_touch("/bad.c") == 0);
    assert(ramfs_write("/bad.c", bad_src, strlen(bad_src)) == 0);
    cap_reset();
    assert(poscc_compile_file("/bad.c", "/bad.pbin") == -1);
    assert(strstr(g_cap, "error:") != NULL);

    const char *div0_src = "int main(void) { int a = 5; int b = 0; return a / b; }\n";
    assert(ramfs_touch("/div0.c") == 0);
    assert(ramfs_write("/div0.c", div0_src, strlen(div0_src)) == 0);
    cap_reset();
    assert(poscc_compile_and_run("/div0.c", 0, NULL) == -1);
    assert(strstr(g_cap, "division by zero") != NULL);

    printf("POSCC TEST: ALL OK\n");
    return 0;
}
