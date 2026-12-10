/* tools/pkg_test.c — тест пакетного менеджера (apps/pkg.c) на хосте. */
#include "pkg.h"
#include "poscc.h"
#include "app_registry.h"
#include "ramfs.h"
#include "hal.h"
#include "hal_time.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void hal_panic(const char *msg) { fprintf(stderr, "PANIC: %s\n", msg); exit(1); }
void hal_thread_yield(void) {}
const char *hal_arch_name(void) { return "HOST"; }
const char *hal_cpu_name(void)  { return "HostCPU"; }
const char *hal_board_name(void){ return "HostBoard"; }
uint64_t hal_time_ms(void) { return 1000u; }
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

static size_t build_ppkg(uint8_t *out, const char *name, const char *ver, const char *desc,
                         uint8_t type, const void *payload, uint32_t plen) {
    memset(out, 0, PPKG_HDR_SIZE);
    memcpy(out, "PPKG", 4);
    out[4] = PPKG_VERSION;
    out[5] = type;
    strncpy((char *)(out + 6), name, 31);
    strncpy((char *)(out + 38), ver, 15);
    strncpy((char *)(out + 54), desc, 63);
    out[118] = (uint8_t)(plen & 0xFFu);
    out[119] = (uint8_t)((plen >> 8) & 0xFFu);
    out[120] = (uint8_t)((plen >> 16) & 0xFFu);
    out[121] = (uint8_t)((plen >> 24) & 0xFFu);
    memcpy(out + PPKG_HDR_SIZE, payload, plen);
    return PPKG_HDR_SIZE + plen;
}

static const char *g_remote_c = "int main(void) { app_print(\"REMOTE_OK\"); return 7; }\n";

static int mock_http_get(const char *host, uint16_t port, const char *path,
                         uint8_t *out_buf, size_t max_len, size_t *out_len) {
    (void)host; (void)port; (void)max_len;
    if (strcmp(path, "/index.txt") == 0) {
        const char *idx = "remoteapp|2.0.0|Remote test app\n";
        *out_len = strlen(idx);
        memcpy(out_buf, idx, *out_len);
        return 0;
    }
    if (strcmp(path, "/remoteapp.ppkg") == 0) {
        *out_len = build_ppkg(out_buf, "remoteapp", "2.0.0", "Remote test app",
                              PPKG_TYPE_C, g_remote_c, (uint32_t)strlen(g_remote_c));
        return 0;
    }
    return -1;
}

int main(void) {
    hal_mem_init();
    ramfs_init();

    pos_console_ops_t ops = {
        .print = cap_print, .putc = cap_putc,
        .getc = 0, .getc_blocking = 0, .clear = 0, .goto_xy = 0,
        .set_color = 0, .reset_color = 0
    };
    app_runtime_set_console(&ops);
    pkg_set_http_get(mock_http_get);

    /* 1. Локальная установка .ppkg с C-исходником */
    const char *src = "int main(void) { app_print(\"PKG_HELLO\"); return 11; }\n";
    uint8_t pkg_buf[512];
    size_t plen = build_ppkg(pkg_buf, "myhello", "1.0.0", "Hello pkg",
                             PPKG_TYPE_C, src, (uint32_t)strlen(src));
    assert(ramfs_touch("/tmp/myhello.ppkg") == 0);
    assert(ramfs_write("/tmp/myhello.ppkg", (const char *)pkg_buf, plen) == 0);

    assert(pkg_install_file("/tmp/myhello.ppkg") == 0);
    assert(poscc_is_pbin("/bin/myhello.pbin") == 1);

    cap_reset();
    assert(poscc_exec_file("/bin/myhello.pbin", 0, NULL) == 11);
    assert(strcmp(g_cap, "PKG_HELLO") == 0);

    /* 2. pkg update / avail / install по HTTP */
    char *upd_argv[] = { "pkg", "update" };
    assert(pkg_cmd(2, upd_argv) == 0);

    char *inst_argv[] = { "pkg", "install", "remoteapp" };
    assert(pkg_cmd(3, inst_argv) == 0);
    assert(poscc_is_pbin("/bin/remoteapp.pbin") == 1);

    cap_reset();
    assert(poscc_exec_file("/bin/remoteapp.pbin", 0, NULL) == 7);
    assert(strcmp(g_cap, "REMOTE_OK") == 0);

    /* 3. pkg list / remove */
    cap_reset();
    char *list_argv[] = { "pkg", "list" };
    assert(pkg_cmd(2, list_argv) == 0);
    assert(strstr(g_cap, "myhello") != NULL);
    assert(strstr(g_cap, "remoteapp") != NULL);

    char *rm_argv[] = { "pkg", "remove", "myhello" };
    assert(pkg_cmd(3, rm_argv) == 0);
    assert(!ramfs_lookup("/bin/myhello.pbin"));

    printf("PKG TEST: ALL OK\n");
    return 0;
}
