/* fs/ramfs.c — плоский список записей с полными путями вместо настоящего
 * дерева указателей: проще реализовать без malloc/free (у нас его и нет —
 * только bump-аллокатор в hal_mem.c), при этом снаружи ведёт себя как
 * обычная ФС с директориями.
 */
#include "ramfs.h"

static ramfs_file_t g_entries[RAMFS_MAX_ENTRIES];

static size_t str_len(const char *s) {
    size_t n = 0;
    while (s[n]) n++;
    return n;
}

static int str_eq(const char *a, const char *b) {
    while (*a && *b) { if (*a != *b) return 0; a++; b++; }
    return *a == *b;
}

static void str_copy(char *dst, const char *src, size_t max) {
    size_t i = 0;
    while (src[i] && i < max - 1) { dst[i] = src[i]; i++; }
    dst[i] = '\0';
}

/* Пути без ведущего '/' считаются лежащими в корне — так старый плоский
 * текстовый shell.c (ramfs_touch("welcome.txt")) продолжает работать
 * ровно как раньше, когда директорий не было вообще. */
static void normalize_path(const char *in, char *out, size_t max) {
    if (in[0] == '/') {
        str_copy(out, in, max);
    } else {
        out[0] = '/';
        str_copy(out + 1, in, max - 1);
    }

    /* срезаем конечный слэш, если путь не просто "/" */
    size_t len = str_len(out);
    if (len > 1 && out[len - 1] == '/')
        out[len - 1] = '\0';
}

/* Последний сегмент пути — то, что показывает ls */
static void extract_name(const char *path, char *out, size_t max) {
    size_t len = str_len(path);
    size_t start = 0;
    for (size_t i = 0; i < len; i++)
        if (path[i] == '/') start = i + 1;

    if (start >= len) { str_copy(out, "/", max); return; }
    str_copy(out, path + start, max);
}

/* Родительская директория пути; "/" для всего, что лежит прямо в корне */
static void parent_dir(const char *path, char *out, size_t max) {
    size_t len = str_len(path);
    size_t last_slash = 0;
    int found = 0;

    for (size_t i = 0; i < len; i++)
        if (path[i] == '/') { last_slash = i; found = 1; }

    if (!found || last_slash == 0) {
        str_copy(out, "/", max);
        return;
    }

    size_t n = last_slash;
    if (n >= max) n = max - 1;
    for (size_t i = 0; i < n; i++) out[i] = path[i];
    out[n] = '\0';
}

static ramfs_file_t *find_slot(const char *norm_path) {
    for (size_t i = 0; i < RAMFS_MAX_ENTRIES; i++)
        if (g_entries[i].used && str_eq(g_entries[i].path, norm_path))
            return &g_entries[i];
    return NULL;
}

static ramfs_file_t *alloc_entry(void) {
    for (size_t i = 0; i < RAMFS_MAX_ENTRIES; i++)
        if (!g_entries[i].used)
            return &g_entries[i];
    return NULL;
}

static int create_entry(const char *path, int is_dir) {
    char norm[RAMFS_MAX_PATH_LEN];
    normalize_path(path, norm, sizeof(norm));

    if (find_slot(norm)) return 0;   /* уже существует — не ошибка (как touch/mkdir -p) */

    ramfs_file_t *e = alloc_entry();
    if (!e) return -1;

    str_copy(e->path, norm, sizeof(e->path));
    extract_name(norm, e->name, sizeof(e->name));
    e->is_dir = is_dir;
    e->is_symlink = 0;
    e->size = 0;
    e->used = 1;
    ramfs_persist_save(g_entries, (size_t)(e - g_entries));
    return 0;
}

void ramfs_init(void) {
    for (size_t i = 0; i < RAMFS_MAX_ENTRIES; i++)
        g_entries[i].used = 0;

    /* Если есть диск — поднимаем дерево с него. Имя (последний сегмент)
       на диске не хранится, его вычисляем из пути. */
    int loaded = ramfs_persist_attach(g_entries, RAMFS_MAX_ENTRIES);
    if (loaded) {
        for (size_t i = 0; i < RAMFS_MAX_ENTRIES; i++)
            if (g_entries[i].used)
                extract_name(g_entries[i].path, g_entries[i].name, sizeof(g_entries[i].name));
    }

    /* Корень и базовые системные каталоги обязаны быть всегда. */
    create_entry("/", 1);
    create_entry("/bin", 1);
    create_entry("/etc", 1);
    create_entry("/var", 1);
    create_entry("/tmp", 1);

    /* Опознавательные файлы системы. Их читают libc-программы:
     * /etc/os-release — «какая это система», /etc/passwd — getpwuid_r()
     * для имени пользователя. Заводим только если файла ещё нет, чтобы не
     * затирать то, что пользователь отредактировал на диске. */
    if (!ramfs_lookup("/etc/os-release")) {
        static const char os_release[] =
            "NAME=\"proshivkaOS\"\n"
            "PRETTY_NAME=\"proshivkaOS NEXT " PROSHIVKAOS_VERSION "\"\n"
            "ID=proshivkaos\n"
            "VERSION_ID=\"" PROSHIVKAOS_VERSION "\"\n"
            "HOME_URL=\"https://github.com/proshivkaos\"\n";
        create_entry("/etc/os-release", 0);
        ramfs_write("/etc/os-release", os_release, sizeof(os_release) - 1u);
    }
    if (!ramfs_lookup("/etc/passwd")) {
        static const char passwd[] =
            "root:x:0:0:root:/:/bin/sh\n";
        create_entry("/etc/passwd", 0);
        ramfs_write("/etc/passwd", passwd, sizeof(passwd) - 1u);
    }

    /* Приветственный файл — только на пустой системе (первый запуск или
       нет диска), чтобы не воскрешать то, что пользователь изменил. */
    if (!loaded) {
        create_entry("/welcome.txt", 0);
        ramfs_write("/welcome.txt", "proshivkaOS NEXT RamFS rabotaet.\n", 34);
    }
}

int ramfs_touch(const char *path) { return create_entry(path, 0); }
int ramfs_mkdir(const char *path) { return create_entry(path, 1); }

int ramfs_symlink(const char *target, const char *path) {
    if (!target || !path) return -1;
    size_t n = str_len(target);
    if (!n || n >= RAMFS_MAX_PATH_LEN || create_entry(path, 0) != 0) return -1;
    char norm[RAMFS_MAX_PATH_LEN]; normalize_path(path, norm, sizeof(norm));
    ramfs_file_t *e = find_slot(norm);
    if (!e || e->is_dir || e->size) return -1;
    for (size_t i = 0; i < n; ++i) e->data[i] = (uint8_t)target[i];
    e->data[n] = 0; e->size = n; e->is_symlink = 1;
    ramfs_persist_save(g_entries, (size_t)(e - g_entries));
    return 0;
}

long ramfs_readlink(const char *path, char *buf, size_t size) {
    char norm[RAMFS_MAX_PATH_LEN]; normalize_path(path, norm, sizeof(norm));
    ramfs_file_t *e = find_slot(norm);
    if (!e) return -1;
    if (!e->is_symlink) return -2;
    size_t n = e->size < size ? e->size : size;
    for (size_t i = 0; i < n; ++i) buf[i] = (char)e->data[i];
    return (long)n;
}

static int dir_has_children(const char *norm_dir) {
    for (size_t i = 0; i < RAMFS_MAX_ENTRIES; i++) {
        if (!g_entries[i].used || str_eq(g_entries[i].path, "/")) continue;
        char parent[RAMFS_MAX_PATH_LEN];
        parent_dir(g_entries[i].path, parent, sizeof(parent));
        if (str_eq(parent, norm_dir)) return 1;
    }
    return 0;
}

int ramfs_rm(const char *path) {
    char norm[RAMFS_MAX_PATH_LEN];
    normalize_path(path, norm, sizeof(norm));
    if (str_eq(norm, "/")) return -1;

    ramfs_file_t *e = find_slot(norm);
    if (!e) return -1;
    if (e->is_dir && dir_has_children(norm)) return -2;

    e->used = 0;
    e->is_dir = 0;
    e->is_symlink = 0;
    e->size = 0;
    e->path[0] = '\0';
    e->name[0] = '\0';
    ramfs_persist_save(g_entries, (size_t)(e - g_entries));
    return 0;
}

int ramfs_rm_force(const char *path) {
    char norm[RAMFS_MAX_PATH_LEN];
    normalize_path(path, norm, sizeof(norm));
    if (str_eq(norm, "/")) return -1;

    if (!find_slot(norm)) return 0;

    size_t nlen = str_len(norm);
    for (size_t i = 0; i < RAMFS_MAX_ENTRIES; i++) {
        if (!g_entries[i].used) continue;
        const char *p = g_entries[i].path;
        size_t plen = str_len(p);
        int match = str_eq(p, norm);
        if (!match && plen > nlen && p[nlen] == '/') {
            match = 1;
            for (size_t k = 0; k < nlen; k++) {
                if (p[k] != norm[k]) { match = 0; break; }
            }
        }
        if (match) {
            g_entries[i].used = 0;
            g_entries[i].is_dir = 0;
            g_entries[i].size = 0;
            g_entries[i].path[0] = '\0';
            g_entries[i].name[0] = '\0';
            ramfs_persist_save(g_entries, i);
        }
    }
    return 0;
}

int ramfs_rename(const char *old_path, const char *new_path) {
    char norm_old[RAMFS_MAX_PATH_LEN];
    char norm_new[RAMFS_MAX_PATH_LEN];
    normalize_path(old_path, norm_old, sizeof(norm_old));
    normalize_path(new_path, norm_new, sizeof(norm_new));

    if (str_eq(norm_old, "/") || str_eq(norm_new, "/")) return -1;
    if (str_eq(norm_old, norm_new)) return find_slot(norm_old) ? 0 : -1;

    ramfs_file_t *e = find_slot(norm_old);
    if (!e) return -1;
    if (e->is_dir && dir_has_children(norm_old)) return -1;

    /* Существующий файл назначения заменяется. Каталоги не заменяем. */
    ramfs_file_t *dst = find_slot(norm_new);
    if (dst) {
        if (dst->is_dir || e->is_dir) return -1;
        dst->used = 0;
        dst->is_dir = 0;
        dst->is_symlink = 0;
        dst->size = 0;
        dst->path[0] = '\0';
        dst->name[0] = '\0';
        ramfs_persist_save(g_entries, (size_t)(dst - g_entries));
    }

    char old_path_copy[RAMFS_MAX_PATH_LEN];
    str_copy(old_path_copy, e->path, sizeof(old_path_copy));
    str_copy(e->path, norm_new, sizeof(e->path));
    extract_name(norm_new, e->name, sizeof(e->name));

    if (!e->is_dir && e->size > RAMFS_MAX_FILE_SIZE) {
        if (ramfs_persist_rename(g_entries, (size_t)(e - g_entries)) != 0) {
            str_copy(e->path, old_path_copy, sizeof(e->path));
            extract_name(old_path_copy, e->name, sizeof(e->name));
            return -1;
        }
    } else {
        ramfs_persist_save(g_entries, (size_t)(e - g_entries));
    }
    return 0;
}

int ramfs_write(const char *path, const char *data, size_t len) {
    char norm[RAMFS_MAX_PATH_LEN];
    normalize_path(path, norm, sizeof(norm));

    ramfs_file_t *e = find_slot(norm);
    if (!e || e->is_dir || e->is_symlink) return -1;

    if (len > RAMFS_MAX_FILE_SIZE) {
        /* Большой файл: хвост уходит прямо на диск. Не вышло — старое
           содержимое остаётся как было (молча обрезать было бы потерей данных). */
        if (len > RAMFS_MAX_BIG_SIZE || !ramfs_persist_big_ok()) return -2;
        int rc = ramfs_persist_write_big(g_entries, (size_t)(e - g_entries),
                                         (const uint8_t *)data, len);
        if (rc != 0) return rc;
        /* На диске всё лежит — теперь обновляем окно в ОЗУ. */
        for (size_t i = 0; i < RAMFS_MAX_FILE_SIZE; i++) e->data[i] = (uint8_t)data[i];
        e->size = len;
        return 0;
    }

    for (size_t i = 0; i < len; i++) e->data[i] = (uint8_t)data[i];
    e->size = len;
    ramfs_persist_save(g_entries, (size_t)(e - g_entries));
    return 0;
}

long ramfs_read(const char *path, size_t off, void *buf, size_t len) {
    char norm[RAMFS_MAX_PATH_LEN];
    normalize_path(path, norm, sizeof(norm));

    ramfs_file_t *e = find_slot(norm);
    if (!e || e->is_dir) return -1;
    if (off >= e->size) return 0;
    if (len > e->size - off) len = e->size - off;

    uint8_t *out = (uint8_t *)buf;
    size_t done = 0;
    if (off < RAMFS_MAX_FILE_SIZE) {                 /* начало — из окна */
        size_t n = RAMFS_MAX_FILE_SIZE - off;
        if (n > len) n = len;
        for (size_t i = 0; i < n; i++) out[i] = e->data[off + i];
        done = n;
    }
    if (done < len) {                                /* остальное — с диска */
        size_t tail_off = off + done - RAMFS_MAX_FILE_SIZE;
        if (ramfs_persist_read_tail((size_t)(e - g_entries), tail_off, out + done, len - done) != 0)
            return -1;
    }
    return (long)len;
}

/* ---------------- Потоковая запись ---------------- */
/* Состояние одно на систему: zip/unzip пишут по одному файлу за раз. */
static int    g_stream_open;
static int    g_stream_big;
static size_t g_stream_index;
static size_t g_stream_off;
static char   g_stream_path[RAMFS_MAX_PATH_LEN];

int ramfs_stream_begin(const char *path) {
    if (g_stream_open || !path) return -1;

    char norm[RAMFS_MAX_PATH_LEN];
    normalize_path(path, norm, sizeof(norm));
    if (!find_slot(norm) && create_entry(norm, 0) != 0) return -1;

    ramfs_file_t *e = find_slot(norm);
    if (!e || e->is_dir || e->is_symlink) return -1;
    if (ramfs_truncate(norm, 0) != 0) return -1;

    e = find_slot(norm);
    if (!e) return -1;
    g_stream_open  = 1;
    g_stream_big   = 0;
    g_stream_index = (size_t)(e - g_entries);
    g_stream_off   = 0;
    str_copy(g_stream_path, norm, sizeof(g_stream_path));

    if (ramfs_persist_big_ok()) {
        if (ramfs_persist_stream_begin(g_entries, g_stream_index) != 0) {
            g_stream_open = 0;
            g_stream_path[0] = '\0';
            return -1;
        }
        g_stream_big = 1;
    }
    return 0;
}

int ramfs_stream_write(const void *buf, size_t len) {
    if (!g_stream_open) return -1;
    if (!len) return 0;
    if (!buf) return -1;

    if (g_stream_big) {
        if (ramfs_persist_stream_write(g_entries, (const uint8_t *)buf, len) != 0)
            return -1;
        g_stream_off += len;
        return 0;
    }

    if (g_stream_off + len > RAMFS_MAX_FILE_SIZE) return -1;
    ramfs_file_t *e = &g_entries[g_stream_index];
    const uint8_t *p = (const uint8_t *)buf;
    for (size_t i = 0; i < len; i++) e->data[g_stream_off + i] = p[i];
    g_stream_off += len;
    e->size = g_stream_off;
    ramfs_persist_save(g_entries, g_stream_index);
    return 0;
}

int ramfs_stream_end(void) {
    if (!g_stream_open) return -1;

    int rc = 0;
    if (g_stream_big) {
        rc = ramfs_persist_stream_end(g_entries, g_stream_index);
    } else {
        g_entries[g_stream_index].size = g_stream_off;
        ramfs_persist_save(g_entries, g_stream_index);
    }
    g_stream_open = 0;
    g_stream_big  = 0;
    /* При ошибке путь оставляем: abort() должен удалить недописанный файл. */
    if (rc == 0) g_stream_path[0] = '\0';
    return rc;
}

void ramfs_stream_abort(void) {
    if (g_stream_open && g_stream_big) ramfs_persist_stream_abort();
    g_stream_open = 0;
    g_stream_big  = 0;
    g_stream_off  = 0;
    if (g_stream_path[0]) {
        char path[RAMFS_MAX_PATH_LEN];
        str_copy(path, g_stream_path, sizeof(path));
        g_stream_path[0] = '\0';
        ramfs_rm_force(path);
    }
}

long ramfs_write_at(const char *path, size_t off, const void *buf, size_t len) {
    char norm[RAMFS_MAX_PATH_LEN];
    normalize_path(path, norm, sizeof(norm));
    ramfs_file_t *e = find_slot(norm);
    if (!e || e->is_dir || e->is_symlink || (len && !buf)) return -1;
    if (len == 0) return 0;
    if (off > RAMFS_MAX_BIG_SIZE || len > RAMFS_MAX_BIG_SIZE - off) return -2;

    size_t end = off + len;
    size_t new_size = end > e->size ? end : e->size;
    if (new_size > RAMFS_MAX_FILE_SIZE) {
        int rc = ramfs_persist_rewrite(g_entries, (size_t)(e - g_entries),
                                       off, buf, len, new_size);
        return rc == 0 ? (long)len : rc;
    }

    /* Файл остаётся в inline-окне: sparse gap обнуляется до применения write. */
    if (off > e->size)
        for (size_t i = e->size; i < off; i++) e->data[i] = 0;
    const uint8_t *src = (const uint8_t *)buf;
    for (size_t i = 0; i < len; i++) e->data[off + i] = src[i];
    if (end > e->size) e->size = end;
    ramfs_persist_save(g_entries, (size_t)(e - g_entries));
    return (long)len;
}

int ramfs_truncate(const char *path, size_t size) {
    char norm[RAMFS_MAX_PATH_LEN];
    normalize_path(path, norm, sizeof(norm));
    ramfs_file_t *e = find_slot(norm);
    if (!e || e->is_dir || e->is_symlink) return -1;
    if (size > RAMFS_MAX_BIG_SIZE) return -2;
    if (size == e->size) return 0;

    if (size > RAMFS_MAX_FILE_SIZE || e->size > RAMFS_MAX_FILE_SIZE) {
        return ramfs_persist_rewrite(g_entries, (size_t)(e - g_entries),
                                     0, NULL, 0, size);
    }

    if (size > e->size)
        for (size_t i = e->size; i < size; i++) e->data[i] = 0;
    else
        for (size_t i = size; i < e->size; i++) e->data[i] = 0;
    e->size = size;
    ramfs_persist_save(g_entries, (size_t)(e - g_entries));
    return 0;
}

void ramfs_space(uint32_t *free_bytes, uint32_t *total_bytes) {
    ramfs_persist_space(free_bytes, total_bytes);
}

void ramfs_usage(uint64_t *capacity_bytes, uint64_t *used_bytes,
                 uint32_t *free_entries) {
    uint64_t capacity = (uint64_t)RAMFS_MAX_ENTRIES * RAMFS_MAX_FILE_SIZE;
    uint64_t used = 0;
    uint32_t free_slots = 0;
    for (size_t i = 0; i < RAMFS_MAX_ENTRIES; i++) {
        if (!g_entries[i].used) { free_slots++; continue; }
        if (g_entries[i].is_dir || g_entries[i].is_symlink) continue;
        size_t inline_len = g_entries[i].size;
        if (inline_len > RAMFS_MAX_FILE_SIZE) inline_len = RAMFS_MAX_FILE_SIZE;
        used += (uint64_t)inline_len;
    }
    if (capacity_bytes) *capacity_bytes = capacity;
    if (used_bytes) *used_bytes = used;
    if (free_entries) *free_entries = free_slots;
}

const ramfs_file_t *ramfs_lookup(const char *path) {
    char norm[RAMFS_MAX_PATH_LEN];
    normalize_path(path, norm, sizeof(norm));
    return find_slot(norm);
}

int ramfs_is_dir(const char *path) {
    const ramfs_file_t *e = ramfs_lookup(path);
    return e && e->is_dir;
}

size_t ramfs_list_dir(const char *dir_path, const ramfs_file_t **out, size_t max) {
    char norm_dir[RAMFS_MAX_PATH_LEN];
    normalize_path(dir_path, norm_dir, sizeof(norm_dir));

    size_t n = 0;
    for (size_t i = 0; i < RAMFS_MAX_ENTRIES && n < max; i++) {
        if (!g_entries[i].used) continue;
        if (str_eq(g_entries[i].path, "/")) continue;   /* корень сам себя не листит */

        char parent[RAMFS_MAX_PATH_LEN];
        parent_dir(g_entries[i].path, parent, sizeof(parent));
        if (str_eq(parent, norm_dir))
            out[n++] = &g_entries[i];
    }
    return n;
}

size_t ramfs_list(const ramfs_file_t **out, size_t max) {
    return ramfs_list_dir("/", out, max);
}
