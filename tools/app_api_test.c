/* tools/app_api_test.c — проверка контракта apps/app_api.h на хосте.
 * Компилируется только с -Iapps (без заголовков ядра hal.h / ramfs.h),
 * чтобы гарантировать полную самодостаточность API для сторонних программ.
 */
#define POS_APP_STANDALONE
#define POS_APP_HAS_ARGS
#include "app_api.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static char g_out[256];
static size_t g_out_len = 0;

static void mock_print(const char *s) {
    size_t n = strlen(s);
    if (g_out_len + n < sizeof(g_out)) {
        memcpy(g_out + g_out_len, s, n);
        g_out_len += n;
        g_out[g_out_len] = '\0';
    }
}

static void mock_putc(char c) {
    if (g_out_len + 1 < sizeof(g_out)) {
        g_out[g_out_len++] = c;
        g_out[g_out_len] = '\0';
    }
}

static const char *mock_os_ver(void) { return "0.8.0-test"; }
static const char *mock_arch(void)   { return "HOST"; }
static const char *mock_cpu(void)    { return "TestCPU"; }
static const char *mock_board(void)  { return "TestBoard"; }

static int    mock_fs_exists(const char *p) { return strcmp(p, "/hello.txt") == 0; }
static int    mock_fs_is_dir(const char *p) { return strcmp(p, "/") == 0; }
static long   mock_fs_size(const char *p)   { return strcmp(p, "/hello.txt") == 0 ? 5 : -1; }
static long   mock_fs_read(const char *p, size_t off, void *buf, size_t len) {
    if (strcmp(p, "/hello.txt") != 0 || off >= 5) return 0;
    size_t avail = 5 - off;
    if (len > avail) len = avail;
    memcpy(buf, &"world"[off], len);
    return (long)len;
}

static uint64_t mock_time_ms(void) { return 12345u; }
static uint64_t mock_uptime_s(void) { return 77u; }
static uint64_t mock_uptime_poison(void) { return 999u; }

static char g_stream_buf[64];
static size_t g_stream_len = 0;
static int g_stream_open = 0;
static int mock_stream_begin(const char *path) {
    if (strcmp(path, "/stream.bin") != 0) return -1;
    g_stream_len = 0;
    g_stream_open = 1;
    return 0;
}
static int mock_stream_write(const void *data, size_t len) {
    if (!g_stream_open || g_stream_len + len > sizeof(g_stream_buf)) return -1;
    memcpy(g_stream_buf + g_stream_len, data, len);
    g_stream_len += len;
    return 0;
}
static int mock_stream_end(void) {
    if (!g_stream_open) return -1;
    g_stream_open = 0;
    return 0;
}
static void mock_stream_abort(void) {
    g_stream_open = 0;
    g_stream_len = 0;
}

int app_main_args(int argc, char **argv) {
    assert(app_api_version() == POS_API_VERSION);
    assert(strcmp(app_os_version(), "0.8.0-test") == 0);
    assert(strcmp(app_arch_name(), "HOST") == 0);
    assert(strcmp(app_cpu_name(), "TestCPU") == 0);
    assert(strcmp(app_board_name(), "TestBoard") == 0);
    assert(app_time_ms() == 12345u);
    assert(app_uptime_s() == 77u);

    assert(app_fs_exists("/hello.txt") == 1);
    assert(app_fs_is_dir("/") == 1);
    assert(app_fs_size("/hello.txt") == 5);

    char buf[16] = {0};
    long rd = app_fs_read("/hello.txt", 0, buf, sizeof(buf));
    assert(rd == 5);
    assert(strcmp(buf, "world") == 0);

    void *p = app_alloc(32);
    assert(p != NULL);
    app_free(p);

    /* Графика не подключена — вызовы должны быть безопасными no-op. */
    assert(app_gfx_available() == 0);
    assert(app_gfx_width() == 0);
    app_gfx_clear(POS_COLOR_BLACK);

    app_print("hi");
    if (argc > 1) {
        app_putc(' ');
        app_print(argv[1]);
    }
    return 42;
}

int main(void) {
    pos_api_t api;
    memset(&api, 0, sizeof(api));
    api.version    = POS_API_VERSION;
    api.size       = sizeof(pos_api_t);
    api.print      = mock_print;
    api.putc       = mock_putc;
    api.alloc      = malloc;
    api.free       = free;
    api.time_ms    = mock_time_ms;
    api.uptime_s   = mock_uptime_s;
    api.fs_exists  = mock_fs_exists;
    api.fs_is_dir  = mock_fs_is_dir;
    api.fs_size    = mock_fs_size;
    api.fs_read    = mock_fs_read;
    api.os_version = mock_os_ver;
    api.arch_name  = mock_arch;
    api.cpu_name   = mock_cpu;
    api.board_name = mock_board;
    api.fs_stream_begin = mock_stream_begin;
    api.fs_stream_write = mock_stream_write;
    api.fs_stream_end   = mock_stream_end;
    api.fs_stream_abort = mock_stream_abort;

    char *argv[] = { "testapp", "ok" };
    int rc = pos_app_entry(&api, 2, argv);
    assert(rc == 42);
    assert(strcmp(g_out, "hi ok") == 0);

    /* Проверка защиты от несовместимого/обрезанного pos_api_t. */
    pos_api_t bad = api;
    bad.size = 8;
    assert(pos_app_entry(&bad, 0, NULL) == -1);
    assert(pos_app_entry(NULL, 0, NULL) == -1);

    /* app_uptime_s(): без поля uptime_s — запасной путь app_time_ms() / 1000. */
    pos_api_t no_uptime = api;
    no_uptime.uptime_s = NULL;
    g_pos_api = &no_uptime;
    assert(app_uptime_s() == 12u);   /* 12345 мс -> 12 с */

    /* Таблица от более старого ядра: size не покрывает uptime_s. Поле читать
     * нельзя (за границей таблицы мусор), даже если там «лежит» указатель. */
    pos_api_t old_kernel = api;
    old_kernel.size = (uint32_t)offsetof(pos_api_t, uptime_s);
    old_kernel.uptime_s = mock_uptime_poison;
    g_pos_api = &old_kernel;
    assert(app_uptime_s() == 12u);

    /* Совсем без таблицы — безопасный 0. */
    g_pos_api = NULL;
    assert(app_uptime_s() == 0u);

    /* Потоковая запись: доступна в полной таблице. */
    g_pos_api = &api;
    assert(app_fs_stream_available() == 1);
    assert(app_fs_stream_begin("/stream.bin") == 0);
    assert(app_fs_stream_write("abc", 3) == 0);
    assert(app_fs_stream_write("def", 3) == 0);
    assert(app_fs_stream_end() == 0);
    assert(g_stream_len == 6 && memcmp(g_stream_buf, "abcdef", 6) == 0);

    /* Таблица от старого ядра без полей потоковой записи. */
    pos_api_t old_no_stream = api;
    old_no_stream.size = (uint32_t)offsetof(pos_api_t, fs_stream_begin);
    g_pos_api = &old_no_stream;
    assert(app_fs_stream_available() == 0);
    assert(app_fs_stream_begin("/stream.bin") == -1);
    assert(app_fs_stream_write("x", 1) == -1);
    assert(app_fs_stream_end() == -1);
    app_fs_stream_abort();   /* no-op */

    printf("APP API TEST: ALL OK\n");
    return 0;
}
