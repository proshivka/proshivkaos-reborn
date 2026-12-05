/* tools/buildsys_test.c — хост-тесты cmake и ninja поверх RamFS и poscc */
#include "buildsys.h"
#include "poscc.h"
#include "app_registry.h"
#include "ramfs.h"
#include "hal.h"
#include "hal_time.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Заглушки HAL для хоста */
void hal_panic(const char *msg) { fprintf(stderr, "PANIC: %s\n", msg); exit(1); }
void hal_thread_yield(void) {}
const char *hal_arch_name(void) { return "HOST"; }
const char *hal_cpu_name(void)  { return "HostCPU"; }
const char *hal_board_name(void){ return "HostBoard"; }
uint64_t hal_time_ms(void) { return 1000u; }
uint64_t hal_time_us(void) { return 1000000u; }
void hal_time_delay_ms(uint32_t ms) { (void)ms; }
void hal_time_rtc(int *y, int *mo, int *d, int *h, int *mi, int *s) {
    if (y) *y = 2026; if (mo) *mo = 12; if (d) *d = 3;
    if (h) *h = 12; if (mi) *mi = 0; if (s) *s = 0;
}

static char g_out[4096];
static size_t g_out_len = 0;

static void cap_print(const char *s) {
    size_t n = strlen(s);
    if (g_out_len + n < sizeof(g_out)) {
        memcpy(g_out + g_out_len, s, n);
        g_out_len += n;
        g_out[g_out_len] = '\0';
    }
}
static void cap_putc(char c) {
    if (g_out_len + 1 < sizeof(g_out)) {
        g_out[g_out_len++] = c;
        g_out[g_out_len] = '\0';
    }
}
static void cap_reset(void) { g_out_len = 0; g_out[0] = '\0'; }

static void bs_test_print(void *user, const char *s) {
    (void)user;
    cap_print(s);
}

static int bs_test_exec(void *user, char *line) {
    (void)user;
    char *argv[16];
    int argc = 0;
    char *p = line;
    while (*p && argc < 16) {
        while (*p == ' ') p++;
        if (!*p) break;
        argv[argc++] = p;
        while (*p && *p != ' ') p++;
        if (*p) *p++ = '\0';
    }
    if (argc == 0) return 0;

    if ((strcmp(argv[0], "cc") == 0 || strcmp(argv[0], "c++") == 0) &&
        argc == 4 && strcmp(argv[2], "-o") == 0) {
        if (strcmp(argv[0], "c++") == 0)
            return poscxx_compile_file(argv[1], argv[3]) == 0 ? 0 : 1;
        return poscc_compile_file(argv[1], argv[3]) == 0 ? 0 : 1;
    }
    return 127;
}

static void write_file(const char *path, const char *data) {
    ramfs_touch(path);
    assert(ramfs_write(path, data, strlen(data)) == 0);
}

int main(void) {
    hal_mem_init();
    ramfs_init();
    pos_console_ops_t ops = { cap_print, cap_putc, 0, 0, 0, 0, 0, 0 };
    app_runtime_set_console(&ops);

    buildsys_ctx_t ctx = { 0, "/", bs_test_print, bs_test_exec, 0, 0 };

    /* 1. Многофайловый C-проект: add_library + add_executable + target_link_libraries */
    assert(ramfs_mkdir("/proj") == 0);
    write_file("/proj/math.c",
        "int add_nums(int a, int b) { return a + b; }\n");
    write_file("/proj/main.c",
        "int add_nums(int a, int b);\n"
        "int main(void) { return add_nums(40, 2); }\n");
    write_file("/proj/CMakeLists.txt",
        "cmake_minimum_required(VERSION 3.10)\n"
        "project(Calc)\n"
        "set(ENABLE_MATH ON)\n"
        "if(ENABLE_MATH)\n"
        "  add_library(mathlib STATIC math.c)\n"
        "endif()\n"
        "add_executable(calc main.c)\n"
        "target_link_libraries(calc mathlib)\n");

    char *cm_args[] = { "cmake", "-S", "/proj", "-B", "/proj/build" };
    cap_reset();
    assert(cmake_main(&ctx, 5, cm_args) == 0);
    assert(ramfs_lookup("/proj/build/build.ninja") != 0);

    char *build_args[] = { "cmake", "--build", "/proj/build" };
    cap_reset();
    assert(cmake_main(&ctx, 3, build_args) == 0);
    assert(poscc_is_pbin("/proj/build/calc.pbin") == 1);
    assert(poscc_exec_file("/proj/build/calc.pbin", 0, 0) == 42);

    /* 2. Повторная инкрементальная сборка: ничего не должно пересобираться */
    char *nj_args[] = { "ninja", "-C", "/proj/build" };
    cap_reset();
    assert(ninja_main(&ctx, 3, nj_args) == 0);
    assert(strstr(g_out, "актуально") != 0);

    /* 3. Изменение исходника -> инкрементальная пересборка */
    write_file("/proj/math.c",
        "int add_nums(int a, int b) { return a + b + 10; }\n");
    cap_reset();
    assert(ninja_main(&ctx, 3, nj_args) == 0);
    assert(poscc_exec_file("/proj/build/calc.pbin", 0, 0) == 52);

    /* 4. Очистка ninja -t clean */
    char *clean_args[] = { "ninja", "-C", "/proj/build", "-t", "clean" };
    assert(ninja_main(&ctx, 5, clean_args) == 0);
    assert(ramfs_lookup("/proj/build/calc.pbin") == 0);

    /* 5. C++-проект */
    assert(ramfs_mkdir("/cpp") == 0);
    write_file("/cpp/app.cpp",
        "struct Box { int v; int get() { return v; } };\n"
        "int main() { Box b; b.v = 77; return b.get(); }\n");
    write_file("/cpp/CMakeLists.txt",
        "project(CppDemo)\n"
        "add_executable(cppapp app.cpp)\n");
    char *cpp_cm[] = { "cmake", "/cpp" };
    ctx.cwd = "/cpp";
    assert(cmake_main(&ctx, 2, cpp_cm) == 0);
    char *cpp_nj[] = { "ninja" };
    assert(ninja_main(&ctx, 1, cpp_nj) == 0);
    assert(poscc_exec_file("/cpp/cppapp.pbin", 0, 0) == 77);

    printf("buildsys_test: ALL OK\n");
    return 0;
}
