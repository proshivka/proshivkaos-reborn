/* apps/pkg.c — пакетный менеджер proshivkaOS поверх app_api.h и poscc.h. */
#include "pkg.h"
#include "app_api.h"
#include "poscc.h"

#define PKG_BUF_MAX      16384
#define PKG_DB_MAX       4096
#define PKG_LINE_MAX     160

static pkg_http_get_fn g_http_get = 0;
static char     g_repo_host[64] = "10.0.2.2";
static uint16_t g_repo_port = 8080;

static uint8_t  g_pkg_buf[PKG_BUF_MAX];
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

static void build_bin_path(const char *name, char *out, size_t max) {
    size_t n = 0;
    const char *pfx = "/bin/";
    for (size_t i = 0; pfx[i] && n < max - 1; i++) out[n++] = pfx[i];
    for (size_t i = 0; name[i] && n < max - 6; i++) out[n++] = name[i];
    const char *ext = ".pbin";
    for (size_t i = 0; ext[i] && n < max - 1; i++) out[n++] = ext[i];
    out[n] = '\0';
}

static void build_tmp_c_path(const char *name, char *out, size_t max) {
    size_t n = 0;
    const char *pfx = "/tmp/";
    for (size_t i = 0; pfx[i] && n < max - 1; i++) out[n++] = pfx[i];
    for (size_t i = 0; name[i] && n < max - 3; i++) out[n++] = name[i];
    out[n++] = '.';
    out[n++] = 'c';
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

static int install_from_buffer(const uint8_t *buf, size_t len) {
    if (len < PPKG_HDR_SIZE ||
        buf[0] != 'P' || buf[1] != 'P' || buf[2] != 'K' || buf[3] != 'G' ||
        buf[4] != PPKG_VERSION) {
        app_print("pkg: invalid .ppkg header\n");
        return -1;
    }

    uint8_t type = buf[5];
    char name[32], ver[16], desc[64];
    read_cstr(buf + 6, 32, name, sizeof(name));
    read_cstr(buf + 38, 16, ver, sizeof(ver));
    read_cstr(buf + 54, 64, desc, sizeof(desc));
    uint32_t plen = get_le32(buf + 118);

    if (!name[0] || PPKG_HDR_SIZE + plen > len) {
        app_print("pkg: truncated or invalid payload\n");
        return -1;
    }

    app_fs_mkdir("/bin");
    app_fs_mkdir("/tmp");
    app_fs_mkdir("/var");

    char bin_path[POS_PATH_MAX];
    build_bin_path(name, bin_path, sizeof(bin_path));

    const uint8_t *payload = buf + PPKG_HDR_SIZE;
    if (type == PPKG_TYPE_C) {
        char tmp_c[POS_PATH_MAX];
        build_tmp_c_path(name, tmp_c, sizeof(tmp_c));
        app_fs_touch(tmp_c);
        if (app_fs_write(tmp_c, payload, plen) != 0) {
            app_print("pkg: failed to write temp source\n");
            return -1;
        }
        int crc = poscc_compile_file(tmp_c, bin_path);
        app_fs_rm(tmp_c);
        if (crc != 0) {
            app_print("pkg: compilation failed\n");
            return -1;
        }
    } else if (type == PPKG_TYPE_PBIN) {
        app_fs_touch(bin_path);
        if (app_fs_write(bin_path, payload, plen) != 0) {
            app_print("pkg: failed to write binary\n");
            return -1;
        }
    } else {
        app_print("pkg: unknown package type\n");
        return -1;
    }

    if (db_update_entry(name, ver, bin_path, desc, 0) != 0) {
        app_print("pkg: failed to update db\n");
        return -1;
    }

    app_print("pkg: installed ");
    app_print(name);
    app_print(" (");
    app_print(ver);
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
    long sz = app_fs_size(ppkg_path);
    if (sz < (long)PPKG_HDR_SIZE || (size_t)sz > sizeof(g_pkg_buf)) {
        app_print("pkg: invalid package size\n");
        return -1;
    }
    if (app_fs_read(ppkg_path, 0, g_pkg_buf, (size_t)sz) != sz) {
        app_print("pkg: read error\n");
        return -1;
    }
    return install_from_buffer(g_pkg_buf, (size_t)sz);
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
    if (g_http_get(g_repo_host, g_repo_port, "/index.txt", g_pkg_buf, sizeof(g_pkg_buf) - 1, &got) != 0) {
        app_print("pkg: не удалось скачать /index.txt\n");
        return -1;
    }
    app_fs_mkdir("/var");
    app_fs_touch(PKG_REPO_PATH);
    if (app_fs_write(PKG_REPO_PATH, g_pkg_buf, got) != 0) {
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
            "  pkg install <файл|имя>   - установить .ppkg (из ФС или с сервера)\n"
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

        /* Пробуем скачать с сервера репозитория */
        if (!g_http_get) {
            app_print("pkg: файл не найден (сеть недоступна): ");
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

        size_t got = 0;
        if (g_http_get(g_repo_host, g_repo_port, url_path, g_pkg_buf, sizeof(g_pkg_buf), &got) != 0) {
            app_print("pkg: не удалось скачать ");
            app_print(url_path);
            app_putc('\n');
            return -1;
        }
        return install_from_buffer(g_pkg_buf, got);
    }

    app_print("pkg: неизвестная подкоманда (см. pkg help)\n");
    return -1;
}
