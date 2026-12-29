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
static uint64_t g_fake_ms = 1000u;   /* подменяется тестами (см. repo/uptime.c) */
uint64_t hal_time_ms(void) { return g_fake_ms; }
uint64_t hal_time_us(void) { return 1000000u; }
void hal_time_delay_ms(uint32_t ms) { (void)ms; }
void hal_time_rtc(int *y, int *mo, int *d, int *h, int *mi, int *s) {
    if (y) *y = 2026;
    if (mo) *mo = 12;
    if (d) *d = 1;
    if (h) *h = 12;
    if (mi) *mi = 0;
    if (s) *s = 0;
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

    /* 2b. app_uptime_s() из байткода (заглушка hal_time_ms() даёт 1000 мс -> 1 с) */
    const char *src_up =
        "int main(void) { return app_uptime_s() == 1 ? 7 : 1; }\n";
    assert(ramfs_touch("/uptime.c") == 0);
    assert(ramfs_write("/uptime.c", src_up, strlen(src_up)) == 0);
    cap_reset();
    assert(poscc_compile_and_run("/uptime.c", 0, NULL) == 7);

    const char *src_up_cpp =
        "int main() { return app_uptime_s() == 1 ? 9 : 1; }\n";
    assert(ramfs_touch("/uptime.cpp") == 0);
    assert(ramfs_write("/uptime.cpp", src_up_cpp, strlen(src_up_cpp)) == 0);
    cap_reset();
    assert(poscxx_compile_and_run("/uptime.cpp", 0, NULL) == 9);

    /* 2c. Пример repo/uptime.c: настоящий файл, чтобы пример не устарел. */
    {
        static char up_src[4096];
        FILE *f = fopen("repo/uptime.c", "rb");
        assert(f != NULL);
        size_t up_len = fread(up_src, 1, sizeof(up_src) - 1, f);
        fclose(f);
        assert(up_len > 0 && up_len < sizeof(up_src) - 1);
        assert(ramfs_touch("/uptime_demo.c") == 0);
        assert(ramfs_write("/uptime_demo.c", up_src, up_len) == 0);

        g_fake_ms = 83000u;                        /* 83 с = 00:01:23 */
        cap_reset();
        assert(poscc_compile_and_run("/uptime_demo.c", 0, NULL) == 0);
        assert(strcmp(g_cap, "Uptime: 83 s (00:01:23)\n") == 0);

        g_fake_ms = 3725000u;                      /* 1 ч 2 м 5 с */
        cap_reset();
        assert(poscc_compile_and_run("/uptime_demo.c", 0, NULL) == 0);
        assert(strcmp(g_cap, "Uptime: 3725 s (01:02:05)\n") == 0);

        g_fake_ms = 999u;                          /* меньше секунды -> 0 */
        cap_reset();
        assert(poscc_compile_and_run("/uptime_demo.c", 0, NULL) == 0);
        assert(strcmp(g_cap, "Uptime: 0 s (00:00:00)\n") == 0);

        g_fake_ms = 83000u;                        /* режим -w: 5 строк */
        cap_reset();
        char *argv_w[] = { "uptime", "-w" };
        assert(poscc_compile_and_run("/uptime_demo.c", 2, argv_w) == 0);
        int lines = 0;
        for (const char *q = g_cap; (q = strstr(q, "Uptime: 83 s")) != NULL; q++) lines++;
        assert(lines == 5);

        g_fake_ms = 1000u;                         /* вернуть значение по умолчанию */
    }

    /* 2d. C++: app_uptime_s() + std::cout (в т.ч. uint64_t и выражения над ним) */
    {
        const char *cpp_up =
            "#include <iostream>\n"
            "using namespace std;\n"
            "class Clock {\n"
            "public:\n"
            "    uint64_t seconds() { return app_uptime_s(); }\n"
            "};\n"
            "int main() {\n"
            "    Clock c;\n"
            "    uint64_t up = c.seconds();\n"
            "    cout << \"Uptime: \" << up << \" s, min: \" << (up / 60) << endl;\n"
            "    std::cout << app_uptime_s() << endl;\n"
            "    return 0;\n"
            "}\n";
        assert(ramfs_touch("/uptime_cout.cpp") == 0);
        assert(ramfs_write("/uptime_cout.cpp", cpp_up, strlen(cpp_up)) == 0);
        g_fake_ms = 125000u;                       /* 125 с */
        cap_reset();
        assert(poscxx_compile_and_run("/uptime_cout.cpp", 0, NULL) == 0);
        assert(strcmp(g_cap, "Uptime: 125 s, min: 2\n125\n") == 0);
        g_fake_ms = 1000u;
    }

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

    /* 4. C++: классы, конструкторы, деструкторы, new/delete, наследование, std::cout */
    const char *cpp1 =
        "#include <iostream>\n"
        "using namespace std;\n"
        "class Base {\n"
        "public:\n"
        "    int v;\n"
        "    int getV() const { return v; }\n"
        "};\n"
        "class Counter : public Base {\n"
        "private:\n"
        "    int step;\n"
        "public:\n"
        "    Counter(int init, int s) : step(s) { this->v = init; }\n"
        "    ~Counter() { cout << \"~\" << v << \" \"; }\n"
        "    void inc() { v += step; }\n"
        "};\n"
        "int main() {\n"
        "    Counter* dyn = new Counter(10, 5);\n"
        "    dyn->inc();\n"
        "    int dv = dyn->getV();\n"
        "    delete dyn;\n"
        "    {\n"
        "        Counter loc(1, 2);\n"
        "        loc.inc();\n"
        "        cout << dv << \":\" << loc.getV() << \" \";\n"
        "    }\n"
        "    bool ok = true;\n"
        "    cout << ok << endl;\n"
        "    return dv;\n"
        "}\n";
    assert(ramfs_touch("/test1.cpp") == 0);
    assert(ramfs_write("/test1.cpp", cpp1, strlen(cpp1)) == 0);
    assert(poscxx_compile_file("/test1.cpp", "/test1_cpp.pbin") == 0);
    assert(poscc_is_pbin("/test1_cpp.pbin") == 1);
    cap_reset();
    assert(poscc_exec_file("/test1_cpp.pbin", 0, NULL) == 15);
    assert(strcmp(g_cap, "~15 15:3 ~3 true\n") == 0);

    /* 5. C++: ссылки, перегрузка функций, namespace, auto, new[], static_cast, nullptr */
    const char *cpp2 =
        "#include <iostream>\n"
        "namespace math {\n"
        "    int add(int a, int b) { return a + b; }\n"
        "    int add(int a, int b, int c) { return a + b + c; }\n"
        "}\n"
        "void swap_ref(int& a, int& b) {\n"
        "    int t = a; a = b; b = t;\n"
        "}\n"
        "int main() {\n"
        "    int x = 3, y = 7;\n"
        "    swap_ref(x, y);\n"
        "    int& rx = x;\n"
        "    rx += 1;\n"
        "    auto s1 = math::add(x, y);\n"
        "    auto s2 = math::add(1, 2, 3);\n"
        "    int* arr = new int[3];\n"
        "    arr[0] = s1; arr[1] = s2; arr[2] = static_cast<int>('A');\n"
        "    int total = arr[0] + arr[1] + arr[2];\n"
        "    delete[] arr;\n"
        "    int* p = nullptr;\n"
        "    if (p == nullptr) std::cout << total << std::endl;\n"
        "    return total;\n"
        "}\n";
    assert(ramfs_touch("/test2.cpp") == 0);
    assert(ramfs_write("/test2.cpp", cpp2, strlen(cpp2)) == 0);
    cap_reset();
    /* x=8, y=3 -> s1=11, s2=6, 'A'=65 -> total=82 */
    assert(poscc_compile_and_run("/test2.cpp", 0, NULL) == 82);
    assert(strcmp(g_cap, "82\n") == 0);

    printf("POSCC TEST: ALL OK\n");
    return 0;
}
