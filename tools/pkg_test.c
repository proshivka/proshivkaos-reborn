/* tools/pkg_test.c — тест пакетного менеджера (apps/pkg.c) на хосте. */
#include "pkg.h"
#include "poscc.h"
#include "app_registry.h"
#include "ramfs.h"
#include "hal.h"
#include "hal_time.h"
#include "hal_blk.h"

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

/* ---- поддельный диск в памяти для RamFS v3 (нужен для файлов > 16 КиБ) ---- */
#define T_HEADER_SECTORS 3u
#define T_DATA_SECTORS (RAMFS_MAX_FILE_SIZE / 512u)
#define T_COPY_SECTORS (T_HEADER_SECTORS + T_DATA_SECTORS)
#define T_SLOT_SECTORS (2u * T_COPY_SECTORS)
#define T_TOTAL_SECTORS (1u + (uint64_t)RAMFS_MAX_ENTRIES * T_SLOT_SECTORS)
#define T_CLUSTER_SECTORS (RAMFS_CLUSTER_BYTES / 512u)
#define T_POOL_LBA (((T_TOTAL_SECTORS + T_CLUSTER_SECTORS - 1u) / T_CLUSTER_SECTORS) * T_CLUSTER_SECTORS)
#define T_POOL_CLUSTERS 8u
#define T_DISK_SECTORS (T_POOL_LBA + T_POOL_CLUSTERS * T_CLUSTER_SECTORS)
static uint8_t g_disk[(size_t)T_DISK_SECTORS * 512u];

int hal_blk_init(void) { return 1; }
uint64_t hal_blk_sectors(void) { return T_DISK_SECTORS; }
int hal_blk_read(uint64_t lba, uint32_t n, void *b) {
    if (lba + n > T_DISK_SECTORS) return -1;
    memcpy(b, g_disk + lba * 512u, (size_t)n * 512u);
    return 0;
}
int hal_blk_write(uint64_t lba, uint32_t n, const void *b) {
    if (lba + n > T_DISK_SECTORS) return -1;
    memcpy(g_disk + lba * 512u, b, (size_t)n * 512u);
    return 0;
}
int hal_blk_flush(void) { return 0; }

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

static void put_le16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}
static void put_le32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}
static void put_le64(uint8_t *p, uint64_t v) {
    put_le32(p, (uint32_t)v);
    put_le32(p + 4, (uint32_t)(v >> 32));
}

static void make_x86_64_elf(uint8_t *out, size_t size) {
    assert(size >= 120);
    memset(out, 0, size);
    out[0] = 0x7f; out[1] = 'E'; out[2] = 'L'; out[3] = 'F';
    out[4] = 2; /* ELFCLASS64 */
    out[5] = 1; /* little endian */
    out[6] = 1; /* ELF version */
    put_le16(out + 16, 2);  /* ET_EXEC */
    put_le16(out + 18, 62); /* EM_X86_64 */
    put_le32(out + 20, 1);
    put_le64(out + 32, 64);  /* program header table */
    put_le16(out + 52, 64);
    put_le16(out + 54, 56);
    put_le16(out + 56, 1);
    put_le32(out + 64, 1);   /* PT_LOAD */
    put_le64(out + 64 + 8, 0);
    put_le64(out + 64 + 16, 0x400000);
    put_le64(out + 64 + 24, 0x400000);
    put_le64(out + 64 + 32, size);
    put_le64(out + 64 + 40, size);
    put_le64(out + 64 + 48, 0x1000);
    for (size_t i = 120; i < size; ++i)
        out[i] = (uint8_t)((i * 31u + 7u) & 0xFFu);
}

static const char *g_remote_c = "int main(void) { app_print(\"REMOTE_OK\"); return 7; }\n";

static int mock_http_get(const char *host, uint16_t port, const char *path,
                         uint8_t *out_buf, size_t max_len, size_t *out_len) {
    (void)host; (void)port;
    if (strcmp(path, "/index.txt") == 0) {
        const char *idx = "remoteapp|2.0.0|Remote test app\n"
                          "bigremote|2.0.0|Big remote ELF app\n";
        size_t n = strlen(idx);
        if (n > max_len) return -1;
        memcpy(out_buf, idx, n);
        *out_len = n;
        return 0;
    }
    return -1;
}

static uint8_t g_big_elf[20000];
static uint8_t g_big_pkg[PPKG_HDR_SIZE + sizeof(g_big_elf)];

static int mock_http_download(const char *host, uint16_t port, const char *path,
                              const char *dest_path, size_t max_len,
                              size_t *out_len) {
    (void)host; (void)port;
    static uint8_t small_pkg[512];
    const uint8_t *pkg = NULL;
    size_t pkg_len = 0;

    if (strcmp(path, "/remoteapp.ppkg") == 0) {
        pkg_len = build_ppkg(small_pkg, "remoteapp", "2.0.0", "Remote test app",
                             PPKG_TYPE_C, g_remote_c, (uint32_t)strlen(g_remote_c));
        pkg = small_pkg;
    } else if (strcmp(path, "/bigremote.ppkg") == 0) {
        pkg_len = build_ppkg(g_big_pkg, "bigremote", "2.0.0", "Big remote ELF app",
                             PPKG_TYPE_ELF, g_big_elf, (uint32_t)sizeof(g_big_elf));
        pkg = g_big_pkg;
    } else {
        return -1;
    }
    if (pkg_len > max_len) return -1;
    if (!app_fs_stream_available()) return -1;
    if (app_fs_stream_begin(dest_path) != 0) return -1;
    for (size_t off = 0; off < pkg_len; ) {
        size_t n = pkg_len - off;
        if (n > 4096) n = 4096;
        if (app_fs_stream_write(pkg + off, n) != 0) {
            app_fs_stream_abort();
            return -1;
        }
        off += n;
    }
    if (app_fs_stream_end() != 0) {
        app_fs_stream_abort();
        return -1;
    }
    *out_len = pkg_len;
    return 0;
}

int main(void) {
    hal_mem_init();
    ramfs_init();
    assert(ramfs_persist_state() == RAMFS_PERSIST_FORMATTED);

    pos_console_ops_t ops = {
        .print = cap_print, .putc = cap_putc,
        .getc = 0, .getc_blocking = 0, .clear = 0, .goto_xy = 0,
        .set_color = 0, .reset_color = 0
    };
    app_runtime_set_console(&ops);
    pkg_set_http_get(mock_http_get);
    pkg_set_http_download(mock_http_download);

    make_x86_64_elf(g_big_elf, sizeof(g_big_elf));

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

    /* 2. ELF64 x86_64 package installation (native executable payload). */
    uint8_t mini_elf[120];
    uint8_t elf_pkg_buf[PPKG_HDR_SIZE + sizeof(mini_elf)];
    make_x86_64_elf(mini_elf, sizeof(mini_elf));
    size_t elf_pkg_len = build_ppkg(elf_pkg_buf, "jmsg", "1.0.0", "ELF app",
                                    PPKG_TYPE_ELF, mini_elf, sizeof(mini_elf));
    assert(ramfs_touch("/tmp/jmsg.ppkg") == 0);
    assert(ramfs_write("/tmp/jmsg.ppkg", (const char *)elf_pkg_buf, elf_pkg_len) == 0);
    assert(pkg_install_file("/tmp/jmsg.ppkg") == 0);
    assert(ramfs_lookup("/bin/jmsg.elf") != NULL);
    uint8_t elf_magic[4];
    assert(ramfs_read("/bin/jmsg.elf", 0, elf_magic, sizeof(elf_magic)) == 4);
    assert(elf_magic[0] == 0x7f && elf_magic[1] == 'E' &&
           elf_magic[2] == 'L' && elf_magic[3] == 'F');

    /* 3. Большой ELF-пакет (> 16 KiB) ставится потоково и переживает
     *    перемонтирование RamFS. */
    size_t big_pkg_len = build_ppkg(g_big_pkg, "biglocal", "1.0.0", "Big local ELF",
                                    PPKG_TYPE_ELF, g_big_elf, (uint32_t)sizeof(g_big_elf));
    assert(ramfs_touch("/tmp/biglocal.ppkg") == 0);
    assert(ramfs_write("/tmp/biglocal.ppkg", (const char *)g_big_pkg, big_pkg_len) == 0);

    uint32_t free_before = 0, total_before = 0;
    ramfs_space(&free_before, &total_before);
    assert(total_before > 0);

    assert(pkg_install_file("/tmp/biglocal.ppkg") == 0);

    const ramfs_file_t *f = ramfs_lookup("/bin/biglocal.elf");
    assert(f != NULL && f->size == sizeof(g_big_elf));
    uint8_t last = 0;
    assert(ramfs_read("/bin/biglocal.elf", sizeof(g_big_elf) - 1, &last, 1) == 1);
    assert(last == g_big_elf[sizeof(g_big_elf) - 1]);

    uint32_t free_after = 0, total_after = 0;
    ramfs_space(&free_after, &total_after);
    assert(free_before == free_after + RAMFS_CLUSTER_BYTES);

    ramfs_init();   /* перемонтирование с диска */
    f = ramfs_lookup("/bin/biglocal.elf");
    assert(f != NULL && f->size == sizeof(g_big_elf));
    last = 0;
    assert(ramfs_read("/bin/biglocal.elf", sizeof(g_big_elf) - 1, &last, 1) == 1);
    assert(last == g_big_elf[sizeof(g_big_elf) - 1]);

    /* 4. Обновление пакета заменяет старый файл (big -> small и small -> big). */
    size_t big_jmsg_len = build_ppkg(g_big_pkg, "jmsg", "2.0.0", "Big jmsg",
                                     PPKG_TYPE_ELF, g_big_elf, (uint32_t)sizeof(g_big_elf));
    assert(ramfs_touch("/tmp/bigjmsg.ppkg") == 0);
    assert(ramfs_write("/tmp/bigjmsg.ppkg", (const char *)g_big_pkg, big_jmsg_len) == 0);
    assert(pkg_install_file("/tmp/bigjmsg.ppkg") == 0);
    f = ramfs_lookup("/bin/jmsg.elf");
    assert(f != NULL && f->size == sizeof(g_big_elf));

    assert(pkg_install_file("/tmp/jmsg.ppkg") == 0);
    f = ramfs_lookup("/bin/jmsg.elf");
    assert(f != NULL && f->size == sizeof(mini_elf));

    /* 5. pkg update / avail / install по HTTP (потоковая загрузка в файл) */
    char *upd_argv[] = { "pkg", "update" };
    assert(pkg_cmd(2, upd_argv) == 0);

    char *inst_argv[] = { "pkg", "install", "remoteapp" };
    assert(pkg_cmd(3, inst_argv) == 0);
    assert(poscc_is_pbin("/bin/remoteapp.pbin") == 1);

    cap_reset();
    assert(poscc_exec_file("/bin/remoteapp.pbin", 0, NULL) == 7);
    assert(strcmp(g_cap, "REMOTE_OK") == 0);

    char *inst_big_argv[] = { "pkg", "install", "bigremote" };
    assert(pkg_cmd(3, inst_big_argv) == 0);
    f = ramfs_lookup("/bin/bigremote.elf");
    assert(f != NULL && f->size == sizeof(g_big_elf));
    assert(!ramfs_lookup("/tmp/.pkg-bigremote.ppkg"));

    /* 6. Битый пакет отклоняется, временные файлы не остаются. */
    uint8_t bad_elf[200];
    make_x86_64_elf(bad_elf, sizeof(bad_elf));
    put_le64(bad_elf + 64 + 32, 0xFFFF);   /* filesz больше payload */
    uint8_t bad_pkg[PPKG_HDR_SIZE + sizeof(bad_elf)];
    size_t bad_len = build_ppkg(bad_pkg, "badelf", "1.0.0", "Bad ELF",
                                PPKG_TYPE_ELF, bad_elf, sizeof(bad_elf));
    assert(ramfs_touch("/tmp/badelf.ppkg") == 0);
    assert(ramfs_write("/tmp/badelf.ppkg", (const char *)bad_pkg, bad_len) == 0);
    assert(pkg_install_file("/tmp/badelf.ppkg") != 0);
    assert(!ramfs_lookup("/bin/badelf.elf"));
    assert(!ramfs_lookup("/tmp/.pkg-badelf.bin"));

    /* 7. pkg list / remove */
    cap_reset();
    char *list_argv[] = { "pkg", "list" };
    assert(pkg_cmd(2, list_argv) == 0);
    assert(strstr(g_cap, "myhello") != NULL);
    assert(strstr(g_cap, "remoteapp") != NULL);
    assert(strstr(g_cap, "jmsg") != NULL);
    assert(strstr(g_cap, "biglocal") != NULL);
    assert(strstr(g_cap, "bigremote") != NULL);

    uint32_t free_big = 0, total_big = 0;
    ramfs_space(&free_big, &total_big);
    char *rm_big_argv[] = { "pkg", "remove", "bigremote" };
    assert(pkg_cmd(3, rm_big_argv) == 0);
    assert(!ramfs_lookup("/bin/bigremote.elf"));
    uint32_t free_after_rm = 0, total_after_rm = 0;
    ramfs_space(&free_after_rm, &total_after_rm);
    assert(free_after_rm == free_big + RAMFS_CLUSTER_BYTES);

    char *rm_jmsg_argv[] = { "pkg", "remove", "jmsg" };
    assert(pkg_cmd(3, rm_jmsg_argv) == 0);
    assert(!ramfs_lookup("/bin/jmsg.elf"));

    char *rm_argv[] = { "pkg", "remove", "myhello" };
    assert(pkg_cmd(3, rm_argv) == 0);
    assert(!ramfs_lookup("/bin/myhello.pbin"));

    printf("PKG TEST: ALL OK\n");
    return 0;
}
