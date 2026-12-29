/* apps/pkg.c — пакетный менеджер proshivkaOS поверх app_api.h и poscc.h. */
#include "pkg.h"
#include "app_api.h"
#include "poscc.h"

#define PKG_CHUNK_SIZE   4096u
#define PKG_DB_MAX       (16u * 1024u)
#define PKG_INDEX_MAX    (16u * 1024u)
#define PKG_LINE_MAX     224

static pkg_http_get_fn      g_http_get = 0;
static pkg_http_download_fn g_http_download = 0;
static char     g_repo_host[64] = "10.0.2.2";
static uint16_t g_repo_port = 8080;

static uint8_t  g_index_buf[PKG_INDEX_MAX];
static uint8_t  g_chunk_buf[PKG_CHUNK_SIZE];
static char     g_db_buf[PKG_DB_MAX];
static char     g_db_new[PKG_DB_MAX];

static size_t p_strlen(const char *s) {
    size_t n = 0;
    while (s && s[n]) n++;
    return n;
}

static int p_strcmp(const char *a, const char *b) {
    while (*a && *b && *a == *b) { a++; b++; }
    return (unsigned char)*a - (unsigned char)*b;
}

static void p_strcpy(char *dst, const char *src, size_t max) {
    if (!dst || max == 0) return;
    size_t i = 0;
    while (src && src[i] && i < max - 1) { dst[i] = src[i]; i++; }
    dst[i] = '\0';
}

static void p_memcpy(void *dst, const void *src, size_t n) {
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    for (size_t i = 0; i < n; i++) d[i] = s[i];
}

static uint32_t get_le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint16_t parse_u16(const char *s) {
    uint32_t v = 0;
    while (*s >= '0' && *s <= '9') {
        v = v * 10u + (uint32_t)(*s - '0');
        s++;
    }
    return (uint16_t)v;
}

static void build_payload_path(const char *name, const char *extension,
                               char *out, size_t max) {
    size_t n = 0;
    const char *pfx = "/bin/";
    if (!out || max == 0) return;
    for (size_t i = 0; pfx[i] && n + 1 < max; i++) out[n++] = pfx[i];
    for (size_t i = 0; name[i] && n + 1 < max; i++) out[n++] = name[i];
    for (size_t i = 0; extension[i] && n + 1 < max; i++) out[n++] = extension[i];
    out[n] = '\0';
}

static int valid_pkg_name(const char *name) {
    size_t n = p_strlen(name);
    if (n == 0 || n > 31 || p_strcmp(name, ".") == 0 ||
        p_strcmp(name, "..") == 0) return 0;
    for (size_t i = 0; i < n; ++i) {
        char c = name[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.'))
            return 0;
    }
    return 1;
}

static uint16_t get_le16(const uint8_t *p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint64_t get_le64(const uint8_t *p) {
    return (uint64_t)get_le32(p) | ((uint64_t)get_le32(p + 4) << 32);
}

/* Package ELF payloads must be native x86_64 ET_EXEC images. The ELF runtime
 * performs the complete segment/permission validation again before launch.
 * Читаем только заголовок и таблицу program headers, не весь payload. */
static int valid_x86_64_elf_file(const char *path, size_t off, size_t n) {
    uint8_t eh[64];
    if (!path || n < sizeof(eh) || app_fs_read(path, off, eh, sizeof(eh)) != (long)sizeof(eh))
        return 0;
    if (eh[0] != 0x7f || eh[1] != 'E' || eh[2] != 'L' || eh[3] != 'F' ||
        eh[4] != 2 || eh[5] != 1 || eh[6] != 1 ||
        get_le16(eh + 16) != 2 || get_le16(eh + 18) != 62 ||
        get_le32(eh + 20) != 1 || get_le16(eh + 52) != 64 ||
        get_le16(eh + 54) != 56) return 0;

    uint64_t phoff = get_le64(eh + 32);
    uint16_t phnum = get_le16(eh + 56);
    if (!phnum || phoff > n ||
        (uint64_t)phnum * 56u > (uint64_t)n - phoff) return 0;

    int load_seen = 0;
    for (uint16_t i = 0; i < phnum; ++i) {
        uint8_t ph[56];
        size_t ph_file_off = off + (size_t)phoff + (size_t)i * 56u;
        if (app_fs_read(path, ph_file_off, ph, sizeof(ph)) != (long)sizeof(ph))
            return 0;
        uint32_t type = get_le32(ph);
        if (type != 1u) continue; /* PT_LOAD */
        uint64_t offset = get_le64(ph + 8);
        uint64_t filesz = get_le64(ph + 32);
        uint64_t memsz = get_le64(ph + 40);
        if (filesz > memsz || offset > n || filesz > (uint64_t)n - offset)
            return 0;
        load_seen = 1;
    }
    return load_seen;
}

/* Заголовок .pbin: magic, version, code_size, data_size. */
static int valid_pbin_file(const char *path, size_t off, size_t n) {
    uint8_t h[24];
    if (!path || n < sizeof(h) || app_fs_read(path, off, h, sizeof(h)) != (long)sizeof(h))
        return 0;
    if (get_le32(h) != 0x4E494250u || get_le32(h + 4) != 1u) return 0;
    uint64_t code = get_le32(h + 8);
    uint64_t data = get_le32(h + 12);
    return sizeof(h) + code + data <= n;
}

static void build_tmp_path(const char *name, const char *suffix, char *out, size_t max) {
    size_t n = 0;
    const char *pfx = "/tmp/.pkg-";
    if (!out || max == 0) return;
    for (size_t i = 0; pfx[i] && n + 1 < max; i++) out[n++] = pfx[i];
    for (size_t i = 0; name[i] && n + 1 < max; i++) out[n++] = name[i];
    for (size_t i = 0; suffix[i] && n + 1 < max; i++) out[n++] = suffix[i];
    out[n] = '\0';
}

static void read_cstr(const uint8_t *src, size_t cap, char *out, size_t out_max) {
    size_t i = 0;
    while (i < cap && i < out_max - 1 && src[i]) {
        out[i] = (char)src[i];
        i++;
    }
    out[i] = '\0';
}

/* Разбор строки "name|ver|path|desc" */
static int split_pipe4(const char *line, char *f0, size_t m0,
                       char *f1, size_t m1, char *f2, size_t m2,
                       char *f3, size_t m3) {
    char *outs[4] = { f0, f1, f2, f3 };
    size_t maxs[4] = { m0, m1, m2, m3 };
    int col = 0;
    size_t pos = 0;
    for (int i = 0; i < 4; i++) if (outs[i] && maxs[i]) outs[i][0] = '\0';

    for (size_t i = 0; line[i] && line[i] != '\n' && line[i] != '\r'; i++) {
        if (line[i] == '|') {
            if (col < 3) {
                if (outs[col] && pos < maxs[col]) outs[col][pos] = '\0';
                col++;
                pos = 0;
                continue;
            }
        }
        if (col < 4 && outs[col] && pos + 1 < maxs[col]) {
            outs[col][pos++] = line[i];
            outs[col][pos] = '\0';
        }
    }
    return col >= 2 ? 0 : -1;
}

static long db_load(char *buf, size_t max) {
    if (!app_fs_exists(PKG_DB_PATH)) { buf[0] = '\0'; return 0; }
    long n = app_fs_read(PKG_DB_PATH, 0, buf, max - 1);
    if (n < 0) { buf[0] = '\0'; return 0; }
    buf[n] = '\0';
    return n;
}

static int db_update_entry(const char *name, const char *ver, const char *bin_path,
                           const char *desc, int remove_only) {
    db_load(g_db_buf, sizeof(g_db_buf));
    size_t out_len = 0;
    size_t i = 0;

    while (g_db_buf[i]) {
        char line[PKG_LINE_MAX];
        size_t li = 0;
        while (g_db_buf[i] && g_db_buf[i] != '\n' && li < sizeof(line) - 1) {
            line[li++] = g_db_buf[i++];
        }
        if (g_db_buf[i] == '\n') i++;
        line[li] = '\0';
        if (li == 0) continue;

        char ename[32];
        split_pipe4(line, ename, sizeof(ename), 0, 0, 0, 0, 0, 0);
        if (p_strcmp(ename, name) == 0) continue; /* удаляем старую запись */

        if (out_len + li + 1 < sizeof(g_db_new)) {
            p_memcpy(g_db_new + out_len, line, li);
            out_len += li;
            g_db_new[out_len++] = '\n';
        }
    }

    if (!remove_only) {
        const char *parts[4] = { name, ver, bin_path, desc };
        for (int p = 0; p < 4; p++) {
            size_t pl = p_strlen(parts[p]);
            if (out_len + pl + 2 >= sizeof(g_db_new)) return -1;
            p_memcpy(g_db_new + out_len, parts[p], pl);
            out_len += pl;
            g_db_new[out_len++] = (p < 3) ? '|' : '\n';
        }
    }
    g_db_new[out_len] = '\0';

    app_fs_mkdir("/var");
    app_fs_touch(PKG_DB_PATH);
    return app_fs_write(PKG_DB_PATH, g_db_new, out_len);
}

static int db_find_path(const char *name, char *out, size_t max) {
    if (out && max) out[0] = '\0';
    db_load(g_db_buf, sizeof(g_db_buf));
    size_t i = 0;
    while (g_db_buf[i]) {
        char line[PKG_LINE_MAX];
        size_t li = 0;
        while (g_db_buf[i] && g_db_buf[i] != '\n' && li < sizeof(line) - 1)
            line[li++] = g_db_buf[i++];
        if (g_db_buf[i] == '\n') i++;
        line[li] = '\0';
        if (!li) continue;
        char ename[32], ever[16], epath[POS_PATH_MAX];
        if (split_pipe4(line, ename, sizeof(ename), ever, sizeof(ever),
                        epath, sizeof(epath), 0, 0) == 0 &&
            p_strcmp(ename, name) == 0) {
            p_strcpy(out, epath, max);
            return 1;
        }
    }
    return 0;
}

typedef struct {
    char     name[33];
    char     ver[17];
    char     desc[65];
    uint8_t  type;
    uint32_t payload_len;
} pkg_meta_t;

static int read_pkg_meta(const char *path, pkg_meta_t *m) {
    long sz = app_fs_size(path);
    if (sz < (long)PPKG_HDR_SIZE) {
        app_print("pkg: file is too small to be a package\n");
        return -1;
    }
    if ((uint64_t)sz > PPKG_MAX_SIZE) {
        app_print("pkg: package exceeds size limit\n");
        return -1;
    }

    uint8_t hdr[PPKG_HDR_SIZE];
    if (app_fs_read(path, 0, hdr, PPKG_HDR_SIZE) != (long)PPKG_HDR_SIZE) {
        app_print("pkg: read error\n");
        return -1;
    }
    if (hdr[0] != 'P' || hdr[1] != 'P' || hdr[2] != 'K' || hdr[3] != 'G' ||
        hdr[4] != PPKG_VERSION) {
        app_print("pkg: invalid .ppkg header\n");
        return -1;
    }

    m->type = hdr[5];
    read_cstr(hdr + 6, 32, m->name, sizeof(m->name));
    read_cstr(hdr + 38, 16, m->ver, sizeof(m->ver));
    read_cstr(hdr + 54, 64, m->desc, sizeof(m->desc));
    m->payload_len = get_le32(hdr + 118);

    if (!valid_pkg_name(m->name) || !m->payload_len) {
        app_print("pkg: invalid package name or payload length\n");
        return -1;
    }
    if ((uint64_t)PPKG_HDR_SIZE + m->payload_len != (uint64_t)sz) {
        app_print("pkg: payload length does not match file size\n");
        return -1;
    }
    if (m->type != PPKG_TYPE_C && m->type != PPKG_TYPE_PBIN &&
        m->type != PPKG_TYPE_ELF) {
        app_print("pkg: unknown package type\n");
        return -1;
    }
    return 0;
}

/* Копирует payload из файла пакета в RamFS потоково, кусками по 4 КиБ.
 * На больших пакетах не требует буфера размером со весь пакет. */
static int copy_payload_to_file(const char *src, size_t off, size_t len,
                                const char *dst) {
    if (!app_fs_stream_available()) {
        app_print("pkg: streaming file write is unavailable in this kernel\n");
        return -1;
    }
    if (app_fs_stream_begin(dst) != 0) return -1;

    size_t done = 0;
    while (done < len) {
        size_t n = len - done;
        if (n > sizeof(g_chunk_buf)) n = sizeof(g_chunk_buf);
        long rd = app_fs_read(src, off + done, g_chunk_buf, n);
        if (rd != (long)n) {
            app_fs_stream_abort();
            return -1;
        }
        if (app_fs_stream_write(g_chunk_buf, n) != 0) {
            app_fs_stream_abort();
            return -1;
        }
        done += n;
    }
    if (app_fs_stream_end() != 0) {
        app_fs_stream_abort();
        return -1;
    }
    return 0;
}

static int install_from_file(const char *ppkg_path) {
    pkg_meta_t m;
    if (read_pkg_meta(ppkg_path, &m) != 0) return -1;

    app_fs_mkdir("/bin");
    app_fs_mkdir("/tmp");
    app_fs_mkdir("/var");

    char bin_path[POS_PATH_MAX];
    const char *extension = m.type == PPKG_TYPE_ELF ? ".elf" : ".pbin";
    build_payload_path(m.name, extension, bin_path, sizeof(bin_path));

    if (m.type == PPKG_TYPE_ELF &&
        !valid_x86_64_elf_file(ppkg_path, PPKG_HDR_SIZE, m.payload_len)) {
        app_print("pkg: payload is not a valid x86_64 ELF executable\n");
        return -1;
    }
    if (m.type == PPKG_TYPE_PBIN &&
        !valid_pbin_file(ppkg_path, PPKG_HDR_SIZE, m.payload_len)) {
        app_print("pkg: payload is not a valid PBIN image\n");
        return -1;
    }

    char tmp_bin[POS_PATH_MAX];
    build_tmp_path(m.name, ".bin", tmp_bin, sizeof(tmp_bin));

    if (m.type == PPKG_TYPE_C) {
        char tmp_c[POS_PATH_MAX];
        build_tmp_path(m.name, ".c", tmp_c, sizeof(tmp_c));
        if (copy_payload_to_file(ppkg_path, PPKG_HDR_SIZE, m.payload_len, tmp_c) != 0) {
            app_print("pkg: failed to write temp source (a disk is required above 16 KiB)\n");
            return -1;
        }
        int crc = poscc_compile_file(tmp_c, tmp_bin);
        app_fs_rm(tmp_c);
        if (crc != 0) {
            if (app_fs_exists(tmp_bin)) app_fs_rm(tmp_bin);
            app_print("pkg: compilation failed\n");
            return -1;
        }
    } else {
        if (copy_payload_to_file(ppkg_path, PPKG_HDR_SIZE, m.payload_len, tmp_bin) != 0) {
            app_print("pkg: failed to write executable (a disk is required above 16 KiB)\n");
            return -1;
        }
    }

    char old_path[POS_PATH_MAX];
    int had_old = db_find_path(m.name, old_path, sizeof(old_path));

    /* Атомарная замена: сначала временный файл, затем rename поверх цели. */
    if (app_fs_rename(tmp_bin, bin_path) != 0) {
        if (app_fs_exists(tmp_bin)) app_fs_rm(tmp_bin);
        app_print("pkg: failed to install ");
        app_print(bin_path);
        app_putc('\n');
        return -1;
    }
    if (had_old && old_path[0] && p_strcmp(old_path, bin_path) != 0 &&
        app_fs_exists(old_path))
        app_fs_rm(old_path);

    if (db_update_entry(m.name, m.ver, bin_path, m.desc, 0) != 0) {
        app_print("pkg: failed to update db\n");
        return -1;
    }

    app_print("pkg: installed ");
    app_print(m.name);
    app_print(" (");
    app_print(m.ver);
    app_print(") -> ");
    app_print(bin_path);
    app_putc('\n');
    return 0;
}

int pkg_install_file(const char *ppkg_path) {
    if (!ppkg_path || !app_fs_exists(ppkg_path) || app_fs_is_dir(ppkg_path)) {
        app_print("pkg: file not found: ");
        app_print(ppkg_path ? ppkg_path : "");
        app_putc('\n');
        return -1;
    }
    return install_from_file(ppkg_path);
}

int pkg_remove(const char *name) {
    if (!name || !name[0]) return -1;
    db_load(g_db_buf, sizeof(g_db_buf));

    char bin_path[POS_PATH_MAX];
    int found = 0;
    size_t i = 0;
    while (g_db_buf[i]) {
        char line[PKG_LINE_MAX];
        size_t li = 0;
        while (g_db_buf[i] && g_db_buf[i] != '\n' && li < sizeof(line) - 1) line[li++] = g_db_buf[i++];
        if (g_db_buf[i] == '\n') i++;
        line[li] = '\0';
        char ename[32], ever[16], epath[POS_PATH_MAX];
        if (split_pipe4(line, ename, sizeof(ename), ever, sizeof(ever), epath, sizeof(epath), 0, 0) == 0 &&
            p_strcmp(ename, name) == 0) {
            p_strcpy(bin_path, epath, sizeof(bin_path));
            found = 1;
            break;
        }
    }

    if (!found) {
        app_print("pkg: not installed: ");
        app_print(name);
        app_putc('\n');
        return -1;
    }

    if (app_fs_exists(bin_path)) app_fs_rm(bin_path);
    db_update_entry(name, "", "", "", 1);
    app_print("pkg: removed ");
    app_print(name);
    app_putc('\n');
    return 0;
}

void pkg_set_http_get(pkg_http_get_fn fn) {
    g_http_get = fn;
}

void pkg_set_http_download(pkg_http_download_fn fn) {
    g_http_download = fn;
}

static void cmd_list(void) {
    db_load(g_db_buf, sizeof(g_db_buf));
    if (!g_db_buf[0]) {
        app_print("pkg: нет установленных пакетов\n");
        return;
    }
    size_t i = 0;
    while (g_db_buf[i]) {
        char line[PKG_LINE_MAX];
        size_t li = 0;
        while (g_db_buf[i] && g_db_buf[i] != '\n' && li < sizeof(line) - 1) line[li++] = g_db_buf[i++];
        if (g_db_buf[i] == '\n') i++;
        line[li] = '\0';
        if (!li) continue;
        char n[32], v[16], p[POS_PATH_MAX], d[64];
        if (split_pipe4(line, n, sizeof(n), v, sizeof(v), p, sizeof(p), d, sizeof(d)) == 0) {
            app_print("  "); app_print(n);
            app_print(" ("); app_print(v); app_print(") - ");
            app_print(d[0] ? d : p);
            app_putc('\n');
        }
    }
}

static void cmd_info(const char *name) {
    db_load(g_db_buf, sizeof(g_db_buf));
    size_t i = 0;
    while (g_db_buf[i]) {
        char line[PKG_LINE_MAX];
        size_t li = 0;
        while (g_db_buf[i] && g_db_buf[i] != '\n' && li < sizeof(line) - 1) line[li++] = g_db_buf[i++];
        if (g_db_buf[i] == '\n') i++;
        line[li] = '\0';
        char n[32], v[16], p[POS_PATH_MAX], d[64];
        if (split_pipe4(line, n, sizeof(n), v, sizeof(v), p, sizeof(p), d, sizeof(d)) == 0 &&
            p_strcmp(n, name) == 0) {
            app_print("Package: "); app_print(n); app_putc('\n');
            app_print("Version: "); app_print(v); app_putc('\n');
            app_print("Binary : "); app_print(p); app_putc('\n');
            app_print("Desc   : "); app_print(d); app_putc('\n');
            return;
        }
    }
    app_print("pkg: package not found\n");
}

static int cmd_update(void) {
    if (!g_http_get) {
        app_print("pkg: сеть недоступна в этом профиле\n");
        return -1;
    }
    size_t got = 0;
    if (g_http_get(g_repo_host, g_repo_port, "/index.txt",
                   g_index_buf, sizeof(g_index_buf) - 1, &got) != 0) {
        app_print("pkg: не удалось скачать /index.txt\n");
        return -1;
    }
    app_fs_mkdir("/var");
    app_fs_touch(PKG_REPO_PATH);
    if (app_fs_write(PKG_REPO_PATH, g_index_buf, got) != 0) {
        app_print("pkg: ошибка записи индекса\n");
        return -1;
    }
    app_print("pkg: индекс обновлён\n");
    return 0;
}

static void cmd_avail(void) {
    if (!app_fs_exists(PKG_REPO_PATH)) {
        app_print("pkg: индекс не загружен (выполните pkg update)\n");
        return;
    }
    long n = app_fs_read(PKG_REPO_PATH, 0, g_db_buf, sizeof(g_db_buf) - 1);
    if (n <= 0) { app_print("pkg: индекс пуст\n"); return; }
    g_db_buf[n] = '\0';
    app_print(g_db_buf);
    if (g_db_buf[n - 1] != '\n') app_putc('\n');
}

int pkg_cmd(int argc, char **argv) {
    if (argc < 2 || p_strcmp(argv[1], "help") == 0) {
        app_print(
            "Использование pkg:\n"
            "  pkg list                 - установленные пакеты\n"
            "  pkg info <имя>           - информация о пакете\n"
            "  pkg install <файл|имя>   - установить .ppkg (C, pbin или x86_64 ELF)\n"
            "  pkg remove <имя>         - удалить пакет\n"
            "  pkg update               - обновить индекс с сервера\n"
            "  pkg avail                - доступные пакеты из индекса\n"
            "  pkg repo <host> [port]   - задать адрес сервера репозитория\n"
        );
        return 0;
    }

    if (p_strcmp(argv[1], "list") == 0)   { cmd_list(); return 0; }
    if (p_strcmp(argv[1], "avail") == 0)  { cmd_avail(); return 0; }
    if (p_strcmp(argv[1], "update") == 0) { return cmd_update(); }

    if (p_strcmp(argv[1], "info") == 0) {
        if (argc < 3) { app_print("pkg: укажите имя пакета\n"); return -1; }
        cmd_info(argv[2]);
        return 0;
    }
    if (p_strcmp(argv[1], "remove") == 0) {
        if (argc < 3) { app_print("pkg: укажите имя пакета\n"); return -1; }
        return pkg_remove(argv[2]);
    }
    if (p_strcmp(argv[1], "repo") == 0) {
        if (argc < 3) {
            app_print("pkg repo: ");
            app_print(g_repo_host);
            app_putc('\n');
            return 0;
        }
        p_strcpy(g_repo_host, argv[2], sizeof(g_repo_host));
        if (argc >= 4) g_repo_port = parse_u16(argv[3]);
        app_print("pkg: репозиторий обновлён\n");
        return 0;
    }
    if (p_strcmp(argv[1], "install") == 0) {
        if (argc < 3) { app_print("pkg: укажите файл .ppkg или имя\n"); return -1; }
        if (app_fs_exists(argv[2])) return pkg_install_file(argv[2]);

        if (!valid_pkg_name(argv[2])) {
            app_print("pkg: invalid package name\n");
            return -1;
        }

        /* Пробуем скачать с сервера репозитория сразу в файл RamFS. */
        if (!g_http_download) {
            app_print("pkg: файл не найден (загрузка по сети недоступна): ");
            app_print(argv[2]);
            app_putc('\n');
            return -1;
        }
        char url_path[64];
        size_t up = 0;
        url_path[up++] = '/';
        for (size_t i = 0; argv[2][i] && up < sizeof(url_path) - 6; i++) url_path[up++] = argv[2][i];
        const char *ext = ".ppkg";
        for (size_t i = 0; ext[i] && up < sizeof(url_path) - 1; i++) url_path[up++] = ext[i];
        url_path[up] = '\0';

        char tmp_pkg[POS_PATH_MAX];
        build_tmp_path(argv[2], ".ppkg", tmp_pkg, sizeof(tmp_pkg));

        size_t got = 0;
        if (g_http_download(g_repo_host, g_repo_port, url_path,
                            tmp_pkg, PPKG_MAX_SIZE, &got) != 0) {
            if (app_fs_exists(tmp_pkg)) app_fs_rm(tmp_pkg);
            app_print("pkg: не удалось скачать ");
            app_print(url_path);
            app_putc('\n');
            return -1;
        }
        int rc = pkg_install_file(tmp_pkg);
        if (app_fs_exists(tmp_pkg)) app_fs_rm(tmp_pkg);
        return rc;
    }

    app_print("pkg: неизвестная подкоманда (см. pkg help)\n");
    return -1;
}
