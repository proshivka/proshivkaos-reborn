/* tools/zip_test.c — проверка apps/zip.c и потоковой записи RamFS на хосте.
 *
 * Диск поддельный (массив в памяти), поэтому проверяются оба пути:
 * маленькие файлы в inline-окне и большие — через кластеры. Тесты:
 * потоковая запись кусками разного размера, zip -r + unzip roundtrip,
 * распаковка Deflate (метод 8), отказ от небезопасных путей ("../").
 * Запуск: make test-zip
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ramfs.h"
#include "hal_blk.h"
#include "zip.h"
#include "app_api.h"

#define HDR_SECTORS   3u
#define DATA_SECTORS  (RAMFS_MAX_FILE_SIZE / HAL_BLK_SECTOR)
#define COPY_SECTORS  (HDR_SECTORS + DATA_SECTORS)
#define SLOT_SECTORS  (2u * COPY_SECTORS)
#define TOTAL_SECTORS (1u + (uint64_t)RAMFS_MAX_ENTRIES * SLOT_SECTORS)
#define CL_SECTORS    (RAMFS_CLUSTER_BYTES / HAL_BLK_SECTOR)
#define POOL_LBA      (((TOTAL_SECTORS + CL_SECTORS - 1u) / CL_SECTORS) * CL_SECTORS)
#define TEST_CLUSTERS 16u
#define DISK_SECTORS  (POOL_LBA + (uint64_t)TEST_CLUSTERS * CL_SECTORS)

static uint8_t *g_disk;
static uint64_t g_sectors;

/* ---- поддельный блочный диск ---- */
int hal_blk_init(void) { return g_disk != NULL; }
uint64_t hal_blk_sectors(void) { return g_disk ? g_sectors : 0; }

int hal_blk_read(uint64_t lba, uint32_t n, void *buf) {
    if (!g_disk || lba + n > g_sectors) return -1;
    memcpy(buf, g_disk + lba * HAL_BLK_SECTOR, (size_t)n * HAL_BLK_SECTOR);
    return 0;
}

int hal_blk_write(uint64_t lba, uint32_t n, const void *buf) {
    if (!g_disk || lba + n > g_sectors) return -1;
    memcpy(g_disk + lba * HAL_BLK_SECTOR, buf, (size_t)n * HAL_BLK_SECTOR);
    return 0;
}

int hal_blk_flush(void) { return 0; }

/* ---- консоль для zip.c: app_api поверх stdout ---- */
static void host_print(const char *s) { fputs(s, stdout); }
static void host_putc(char c) { fputc(c, stdout); }
static const pos_api_t g_host_api = {
    .print = host_print,
    .putc  = host_putc,
};
const pos_api_t *pos_api_get(void) { return &g_host_api; }

/* ---- мелкие помощники ---- */
static int failures;

static void check(int cond, const char *what) {
    if (!cond) {
        fprintf(stderr, "FAIL: %s\n", what);
        failures++;
    }
}

static void put16(uint8_t *p, uint16_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static void put32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static int file_equals(const char *path, const uint8_t *data, size_t len) {
    const ramfs_file_t *f = ramfs_lookup(path);
    if (!f || f->is_dir || f->size != len) return 0;
    uint8_t buf[4096];
    size_t off = 0;
    while (off < len) {
        size_t n = len - off;
        if (n > sizeof buf) n = sizeof buf;
        long r = ramfs_read(path, off, buf, n);
        if (r != (long)n || memcmp(buf, data + off, n) != 0) return 0;
        off += n;
    }
    return 1;
}

static int make_file(const char *path, const void *data, size_t len) {
    if (ramfs_touch(path) != 0) return -1;
    return ramfs_write(path, (const char *)data, len);
}

static void fill_pattern(uint8_t *p, size_t len, uint32_t seed) {
    for (size_t i = 0; i < len; i++) {
        seed = seed * 1664525u + 1013904223u;
        p[i] = (uint8_t)(seed >> 24);
    }
}

/* ---- сборка ZIP вручную (для Deflate и небезопасного имени) ---- */
static size_t build_zip(uint8_t *out, const char *name, uint16_t method,
                        uint32_t crc, uint32_t csize, uint32_t usize,
                        const uint8_t *data) {
    size_t nlen = strlen(name);
    size_t p = 0;

    put32(out + p, 0x04034B50u); p += 4;      /* local header */
    put16(out + p, 20);          p += 2;
    put16(out + p, 0);           p += 2;      /* flags */
    put16(out + p, method);      p += 2;
    put16(out + p, 0);           p += 2;      /* time */
    put16(out + p, 0x0021);      p += 2;      /* date 1980-01-01 */
    put32(out + p, crc);         p += 4;
    put32(out + p, csize);       p += 4;
    put32(out + p, usize);       p += 4;
    put16(out + p, (uint16_t)nlen); p += 2;
    put16(out + p, 0);           p += 2;      /* extra */
    memcpy(out + p, name, nlen); p += nlen;
    if (csize) { memcpy(out + p, data, csize); p += csize; }

    uint32_t cd_off = (uint32_t)p;
    put32(out + p, 0x02014B50u); p += 4;      /* central directory */
    put16(out + p, 20);          p += 2;
    put16(out + p, 20);          p += 2;
    put16(out + p, 0);           p += 2;
    put16(out + p, method);      p += 2;
    put16(out + p, 0);           p += 2;
    put16(out + p, 0x0021);      p += 2;
    put32(out + p, crc);         p += 4;
    put32(out + p, csize);       p += 4;
    put32(out + p, usize);       p += 4;
    put16(out + p, (uint16_t)nlen); p += 2;
    put16(out + p, 0);           p += 2;
    put16(out + p, 0);           p += 2;
    put16(out + p, 0);           p += 2;
    put16(out + p, 0);           p += 2;
    put32(out + p, 0);           p += 4;
    put32(out + p, 0);           p += 4;      /* local offset */
    memcpy(out + p, name, nlen); p += nlen;
    uint32_t cd_size = (uint32_t)p - cd_off;

    put32(out + p, 0x06054B50u); p += 4;      /* EOCD */
    put16(out + p, 0);           p += 2;
    put16(out + p, 0);           p += 2;
    put16(out + p, 1);           p += 2;
    put16(out + p, 1);           p += 2;
    put32(out + p, cd_size);     p += 4;
    put32(out + p, cd_off);      p += 4;
    put16(out + p, 0);           p += 2;
    return p;
}

/* raw deflate "The quick brown fox jumps over the lazy dog.\n" * 3 */
static const uint8_t k_deflate[] = {
    0x0b,0xc9,0x48,0x55,0x28,0x2c,0xcd,0x4c,0xce,0x56,0x48,0x2a,0xca,0x2f,0xcf,0x53,
    0x48,0xcb,0xaf,0x50,0xc8,0x2a,0xcd,0x2d,0x28,0x56,0xc8,0x2f,0x4b,0x2d,0x52,0x28,
    0x01,0x4a,0xe7,0x24,0x56,0x55,0x2a,0xa4,0xe4,0xa7,0xeb,0x71,0x85,0xd0,0x4c,0x31,
    0x00
};
static const char k_deflate_text[] =
    "The quick brown fox jumps over the lazy dog.\n"
    "The quick brown fox jumps over the lazy dog.\n"
    "The quick brown fox jumps over the lazy dog.\n";

int main(void) {
    g_sectors = DISK_SECTORS;
    g_disk = calloc((size_t)g_sectors, HAL_BLK_SECTOR);
    if (!g_disk) { fprintf(stderr, "out of memory\n"); return 1; }

    ramfs_init();
    ramfs_mkdir("/in");
    ramfs_mkdir("/in/sub");
    ramfs_mkdir("/out");
    ramfs_mkdir("/out2");
    ramfs_mkdir("/out3");

    static const char hello[] = "hello, proshivkaOS!\n";
    static const char nested[] = "nested file\n";
    check(make_file("/in/hello.txt", hello, sizeof hello - 1) == 0, "write hello");
    check(make_file("/in/sub/nested.txt", nested, sizeof nested - 1) == 0, "write nested");

    /* --- потоковая запись кусками, пересекающая границу окна и кластеров --- */
    size_t stream_len = 2u * 1024u * 1024u + 123u;
    uint8_t *stream_data = malloc(stream_len);
    if (!stream_data) { fprintf(stderr, "out of memory\n"); return 1; }
    fill_pattern(stream_data, stream_len, 7u);

    check(ramfs_stream_begin("/stream.bin") == 0, "stream begin");
    size_t off = 0;
    int ok = 1;
    while (off < stream_len) {
        size_t n = 1000;
        if (n > stream_len - off) n = stream_len - off;
        if (ramfs_stream_write(stream_data + off, n) != 0) { ok = 0; break; }
        off += n;
    }
    check(ok, "stream write");
    check(ramfs_stream_end() == 0, "stream end");
    check(file_equals("/stream.bin", stream_data, stream_len), "stream content");
    check(ramfs_rm_force("/stream.bin") == 0, "stream cleanup");
    free(stream_data);

    /* --- средний файл в окне и большой файл в кластерах --- */
    size_t medium_len = 9000;
    uint8_t *medium = malloc(medium_len);
    size_t big_len = 2u * 1024u * 1024u + 777u;
    uint8_t *big = malloc(big_len);
    if (!medium || !big) { fprintf(stderr, "out of memory\n"); return 1; }
    fill_pattern(medium, medium_len, 11u);
    fill_pattern(big, big_len, 13u);
    check(make_file("/in/medium.bin", medium, medium_len) == 0, "write medium");
    check(make_file("/in/big.bin", big, big_len) == 0, "write big");

    const char *paths[] = {
        "/in/hello.txt", "/in/medium.bin", "/in/big.bin", "/in/sub"
    };
    const char *names[] = {
        "hello.txt", "medium.bin", "big.bin", "sub"
    };
    check(zip_create("/test.zip", 4, paths, names, 1) == 0, "zip create");
    check(ramfs_lookup("/test.zip") != NULL, "zip exists");

    check(unzip_extract("/test.zip", "/out", 1, 0) == 0, "unzip list");
    check(unzip_extract("/test.zip", "/out", 0, 0) == 0, "unzip extract");
    check(file_equals("/out/hello.txt", (const uint8_t *)hello, sizeof hello - 1), "hello roundtrip");
    check(file_equals("/out/sub/nested.txt", (const uint8_t *)nested, sizeof nested - 1), "nested roundtrip");
    check(file_equals("/out/medium.bin", medium, medium_len), "medium roundtrip");
    check(file_equals("/out/big.bin", big, big_len), "big roundtrip");

    /* без -o существующий файл не затирается */
    static const char changed[] = "changed\n";
    check(ramfs_write("/out/hello.txt", changed, sizeof changed - 1) == 0, "modify output");
    check(unzip_extract("/test.zip", "/out", 0, 0) == 0, "unzip skip existing");
    check(file_equals("/out/hello.txt", (const uint8_t *)changed, sizeof changed - 1), "skip existing");
    check(unzip_extract("/test.zip", "/out", 0, 1) == 0, "unzip overwrite");
    check(file_equals("/out/hello.txt", (const uint8_t *)hello, sizeof hello - 1), "overwrite existing");

    /* --- Deflate (метод 8) --- */
    static uint8_t archive[8192];
    size_t alen = build_zip(archive, "deflated.txt", 8,
                            3330670316u, sizeof k_deflate,
                            (uint32_t)strlen(k_deflate_text), k_deflate);
    check(make_file("/deflate.zip", archive, alen) == 0, "write deflate zip");
    check(unzip_extract("/deflate.zip", "/out2", 0, 0) == 0, "unzip deflate");
    check(file_equals("/out2/deflated.txt", (const uint8_t *)k_deflate_text,
                      strlen(k_deflate_text)), "deflate roundtrip");

    /* --- небезопасное имя "../evil.txt" отклоняется --- */
    alen = build_zip(archive, "../evil.txt", 0, 0, 0, 0, NULL);
    check(make_file("/unsafe.zip", archive, alen) == 0, "write unsafe zip");
    check(unzip_extract("/unsafe.zip", "/out3", 0, 0) != 0, "unsafe zip rejected");
    check(ramfs_lookup("/evil.txt") == NULL, "no file outside destination");

    free(medium);
    free(big);
    free(g_disk);

    if (failures) {
        fprintf(stderr, "%d test(s) failed\n", failures);
        return 1;
    }
    printf("zip tests: ok\n");
    return 0;
}
