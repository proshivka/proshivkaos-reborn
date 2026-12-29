/* gui/terminal_app.c */
#include "terminal_app.h"
#include "hal_time.h"
#include "utf8.h"
#include "app_registry.h"
#include "poscc.h"
#include "pkg.h"
#include "editor.h"
#include "sh.h"
#include "buildsys.h"
#include "zip.h"

static void term_ed_get_size(void *ctx, int *r, int *c) {
    terminal_app_t *app = (terminal_app_t *)ctx;
    int rows = gconsole_rows(&app->console);
    int cols = gconsole_cols(&app->console);
    if (rows > GC_MAX_LINES) rows = GC_MAX_LINES;
    if (cols > GC_MAX_LINE_LEN) cols = GC_MAX_LINE_LEN;
    *r = rows;
    *c = cols;
}
static void term_ed_begin(void *ctx) {
    terminal_app_t *app = (terminal_app_t *)ctx;
    gconsole_clear(&app->console);
}
static void term_ed_goto(void *ctx, int row, int col) {
    terminal_app_t *app = (terminal_app_t *)ctx;
    if (col == 0 && row > 0) gconsole_putc(&app->console, '\n');
}
static void term_ed_color(void *ctx, uint8_t fg, uint8_t bg) {
    terminal_app_t *app = (terminal_app_t *)ctx;
    (void)bg;
    uint8_t c = app->console.fg;
    if (fg == HAL_COLOR_DARK_GREY) c = GFX_DARK_GREY;
    else if (fg == HAL_COLOR_BLUE) c = GFX_LIGHT_BLUE;
    else if (fg == HAL_COLOR_BLACK) c = GFX_YELLOW;
    gconsole_set_ink(&app->console, c);
}
static void term_ed_reset(void *ctx) {
    terminal_app_t *app = (terminal_app_t *)ctx;
    gconsole_set_ink(&app->console, app->console.fg);
}
static void term_ed_putc(void *ctx, char ch) {
    terminal_app_t *app = (terminal_app_t *)ctx;
    gconsole_putc(&app->console, ch);
}
static void term_ed_end(void *ctx, int cur_r, int cur_c) {
    terminal_app_t *app = (terminal_app_t *)ctx;
    gconsole_t *gc = &app->console;
    if (cur_r >= 0 && cur_r < gc->line_count && cur_c >= 0 && cur_c < GC_MAX_LINE_LEN) {
        if (cur_c >= gc->line_len[cur_r]) {
            gc->lines[cur_r][cur_c] = '_';
            gc->color[cur_r][cur_c] = GFX_LIGHT_CYAN;
            if (cur_c + 1 <= GC_MAX_LINE_LEN) gc->line_len[cur_r] = cur_c + 1;
        } else {
            if (gc->lines[cur_r][cur_c] == ' ') gc->lines[cur_r][cur_c] = '_';
            gc->color[cur_r][cur_c] = GFX_LIGHT_CYAN;
        }
    }
}

static void term_ed_render(terminal_app_t *app) {
    editor_io_t io = {
        term_ed_get_size, term_ed_begin, term_ed_goto,
        term_ed_color, term_ed_reset, term_ed_putc, term_ed_end, app
    };
    editor_render(&io);
}

static int str_eq(const char *a, const char *b) {
    while (*a && *b) { if (*a != *b) return 0; a++; b++; }
    return *a == *b;
}
static size_t str_len(const char *s) {
    size_t n = 0;
    while (s[n]) n++;
    return n;
}
static void str_copy(char *dst, const char *src, size_t max) {
    size_t i = 0;
    while (src[i] && i < max - 1) { dst[i] = src[i]; i++; }
    dst[i] = '\0';
}

/* Внешние команды (см. terminal_app.h). */
static terminal_ext_cmd_fn ext_cmd;
static const char *ext_help;

void terminal_app_set_ext_command(terminal_ext_cmd_fn fn) { ext_cmd = fn; }
void terminal_app_set_ext_help(const char *text)         { ext_help = text; }
int  terminal_app_cancel_requested(const terminal_app_t *app) { return app->cancel; }

void terminal_app_set_raw(terminal_app_t *app, int on) {
    app->raw = on;
    app->rq_head = app->rq_tail = 0;                 /* то, что набрано «до», не должно попасть в сеанс */
}

int terminal_app_raw_getc(terminal_app_t *app) {
    if (app->rq_head == app->rq_tail) return -1;
    uint8_t c = app->rq[app->rq_head % sizeof app->rq];
    app->rq_head++;
    return c;
}

static int tokenize(char *line, char *argv[], int max_args) {
    int argc = 0;
    char *p = line;
    while (*p && argc < max_args) {
        while (*p == ' ') p++;
        if (!*p) break;
        argv[argc++] = p;
        while (*p && *p != ' ') p++;
        if (*p) { *p = '\0'; p++; }
    }
    return argc;
}

/* Резолвит аргумент-путь относительно текущей директории терминала:
 * "/abs/path" -> как есть; ".." -> родитель cwd; "." или "" -> cwd;
 * "~" -> домашняя директория; иначе -> cwd + "/" + arg. */
static void resolve_path(terminal_app_t *app, const char *arg, char *out, size_t max) {
    if (!arg || arg[0] == '\0') { str_copy(out, app->cwd, max); return; }

    if (arg[0] == '/') { str_copy(out, arg, max); return; }
    if (str_eq(arg, "~")) { str_copy(out, TERM_HOME_DIR, max); return; }
    if (str_eq(arg, ".")) { str_copy(out, app->cwd, max); return; }

    if (str_eq(arg, "..")) {
        size_t len = str_len(app->cwd);
        size_t last_slash = 0;
        int found = 0;
        for (size_t i = 0; i < len; i++)
            if (app->cwd[i] == '/') { last_slash = i; found = 1; }

        if (!found || last_slash == 0) str_copy(out, "/", max);
        else {
            size_t n = last_slash;
            if (n >= max) n = max - 1;
            for (size_t i = 0; i < n; i++) out[i] = app->cwd[i];
            out[n] = '\0';
        }
        return;
    }

    /* обычное имя — присоединяем к cwd */
    size_t cwd_len = str_len(app->cwd);
    if (cwd_len == 1 && app->cwd[0] == '/') {
        out[0] = '/';
        str_copy(out + 1, arg, max - 1);
    } else {
        str_copy(out, app->cwd, max);
        size_t n = str_len(out);
        if (n < max - 1) out[n++] = '/';
        out[n] = '\0';
        str_copy(out + n, arg, max - n);
    }
}

/* Показывает cwd в промпте с подстановкой "~" вместо домашней директории,
 * как в настоящем bash. */
static void write_prompt_path(terminal_app_t *app) {
    size_t home_len = str_len(TERM_HOME_DIR);

    if (str_eq(app->cwd, TERM_HOME_DIR)) {
        gconsole_write(&app->console, "~");
        return;
    }

    /* если cwd лежит внутри домашней директории — подставляем "~" */
    int under_home = 1;
    for (size_t i = 0; i < home_len; i++)
        if (app->cwd[i] != TERM_HOME_DIR[i]) { under_home = 0; break; }
    if (under_home && app->cwd[home_len] != '/') under_home = 0;

    if (under_home) {
        gconsole_write(&app->console, "~");
        gconsole_write(&app->console, app->cwd + home_len);
    } else {
        gconsole_write(&app->console, app->cwd);
    }
}

static void print_prompt(terminal_app_t *app) {
    gconsole_putc(&app->console, '\n');
    gconsole_set_ink(&app->console, GFX_LIGHT_RED);   /* root-промпт красным — конвенция */
    gconsole_write(&app->console, "root@proshivkaOS:");
    write_prompt_path(app);
    gconsole_write(&app->console, "# ");
    gconsole_set_ink(&app->console, app->console.fg);  /* дальше ввод обычным цветом */
}

static void print_error(terminal_app_t *app, const char *msg) {
    gconsole_set_ink(&app->console, GFX_LIGHT_RED);
    gconsole_putc(&app->console, '\n');
    gconsole_write(&app->console, msg);
    gconsole_set_ink(&app->console, app->console.fg);
}

static void write_padded(gconsole_t *gc, unsigned int v, int width) {
    char buf[12];
    int n = 0;
    if (v == 0) buf[n++] = '0';
    while (v > 0) { buf[n++] = (char)('0' + v % 10); v /= 10; }
    while (n < width) buf[n++] = '0';
    for (int i = n - 1; i >= 0; i--) gconsole_putc(gc, buf[i]);
}

static void write_uint(gconsole_t *gc, uint32_t v) {
    write_padded(gc, (unsigned int)v, 1);
}

static void write_size_human(gconsole_t *gc, uint32_t bytes) {
    if (bytes >= 1024u * 1024u) {
        write_uint(gc, bytes / (1024u * 1024u));
        gconsole_write(gc, "M");
    } else if (bytes >= 1024u) {
        write_uint(gc, bytes / 1024u);
        gconsole_write(gc, "K");
    } else {
        write_uint(gc, bytes);
        gconsole_write(gc, "B");
    }
}

static void ramfs_walk_stats(const char *dir, size_t *entries, uint32_t *bytes) {
    const ramfs_file_t *list[RAMFS_MAX_ENTRIES];
    size_t n = ramfs_list_dir(dir, list, RAMFS_MAX_ENTRIES);
    for (size_t i = 0; i < n; i++) {
        (*entries)++;
        if (list[i]->is_dir) {
            ramfs_walk_stats(list[i]->path, entries, bytes);
        } else {
            *bytes += (uint32_t)list[i]->size;
        }
    }
}

typedef struct {
    char  *buf;
    size_t len;
    size_t cap;
} redir_cap_t;

static void redir_capture_putc(char c, void *ctx) {
    redir_cap_t *rc = (redir_cap_t *)ctx;
    if (rc->len < rc->cap) rc->buf[rc->len++] = c;
}

static char g_redir_buf[RAMFS_MAX_FILE_SIZE];
static char g_redir_merge[RAMFS_MAX_FILE_SIZE];

/* Ищет '>' или '>>' в строке команды. Возвращает:
 *   0 — перенаправления нет
 *   1 — найдено ('*' out_file, '*' append), строка обрезана на месте '>'
 *  -1 — синтаксическая ошибка (после '>' не указан файл) */
static int split_redirect(char *line, char **out_file, int *append) {
    for (char *p = line; *p; p++) {
        if (*p == '>') {
            int is_app = (p[1] == '>');
            *p = '\0';
            char *f = p + (is_app ? 2 : 1);
            while (*f == ' ') f++;
            if (!*f) return -1;
            *out_file = f;
            char *end = f;
            while (*end && *end != ' ') end++;
            *end = '\0';
            *append = is_app;
            return 1;
        }
    }
    return 0;
}

static terminal_app_t *g_active_term_app = 0;

static void term_api_print(const char *s) {
    if (g_active_term_app) gconsole_write(&g_active_term_app->console, s);
}
static void term_api_putc(char c) {
    if (g_active_term_app) gconsole_putc(&g_active_term_app->console, c);
}
static int term_api_getc(void) {
    return g_active_term_app ? terminal_app_raw_getc(g_active_term_app) : -1;
}
static void term_api_clear(void) {
    if (g_active_term_app) gconsole_clear(&g_active_term_app->console);
}
static void term_api_color(uint8_t fg, uint8_t bg) {
    (void)bg;
    if (g_active_term_app) gconsole_set_ink(&g_active_term_app->console, fg);
}
static void term_api_reset_color(void) {
    if (g_active_term_app) gconsole_set_ink(&g_active_term_app->console, g_active_term_app->console.fg);
}

static void term_bind_console(terminal_app_t *app, pos_console_ops_t *prev) {
    app_runtime_get_console(prev);
    pos_console_ops_t cur = {
        .print         = term_api_print,
        .putc          = term_api_putc,
        .getc          = term_api_getc,
        .getc_blocking = 0,
        .clear         = term_api_clear,
        .goto_xy       = 0,
        .set_color     = term_api_color,
        .reset_color   = term_api_reset_color
    };
    g_active_term_app = app;
    app_runtime_set_console(&cur);
}

static void term_unbind_console(const pos_console_ops_t *prev) {
    app_runtime_set_console(prev);
    g_active_term_app = 0;
}

static void run_term_registered_app(terminal_app_t *app, const char *name, int argc, char *argv[]) {
    pos_console_ops_t prev;
    term_bind_console(app, &prev);
    gconsole_putc(&app->console, '\n');
    app_run(name, argc, argv);
    term_unbind_console(&prev);
}

static void make_pbin_path(const char *src_path, char *out, size_t max) {
    size_t len = 0;
    while (src_path[len] && len < max - 6) { out[len] = src_path[len]; len++; }
    out[len] = '\0';
    if (len >= 4 && out[len - 4] == '.' && out[len - 3] == 'c' &&
        ((out[len - 2] == 'p' && out[len - 1] == 'p') ||
         (out[len - 2] == 'x' && out[len - 1] == 'x'))) {
        len -= 4;
    } else if (len >= 3 && out[len - 3] == '.' && out[len - 2] == 'c' && out[len - 1] == 'c') {
        len -= 3;
    } else if (len >= 2 && out[len - 2] == '.' && (out[len - 1] == 'c' || out[len - 1] == 'C')) {
        len -= 2;
    }
    const char *ext = ".pbin";
    for (size_t i = 0; ext[i] && len < max - 1; i++) out[len++] = ext[i];
    out[len] = '\0';
}

static int resolve_bin_pbin(const char *name, char *out, size_t max) {
    if (!name || !name[0]) return 0;
    size_t n = 0;
    const char *pfx = "/bin/";
    for (size_t i = 0; pfx[i] && n < max - 1; i++) out[n++] = pfx[i];
    for (size_t i = 0; name[i] && n < max - 6; i++) out[n++] = name[i];
    const char *ext = ".pbin";
    for (size_t i = 0; ext[i] && n < max - 1; i++) out[n++] = ext[i];
    out[n] = '\0';
    return poscc_is_pbin(out);
}

static sh_env_t g_term_sh;
static int run_command(terminal_app_t *app, char *line);

static int term_sh_exec_line(void *user, char *line) {
    return run_command((terminal_app_t *)user, line);
}

static void term_sh_print(void *user, const char *s) {
    terminal_app_t *app = (terminal_app_t *)user;
    gconsole_putc(&app->console, '\n');
    gconsole_write(&app->console, s);
}

static void term_sh_sleep(void *user, uint32_t ms) {
    (void)user;
    hal_time_delay_ms(ms);
}

static void term_sh_resolve(void *user, const char *in, char *out, size_t max) {
    resolve_path((terminal_app_t *)user, in, out, max);
}

static int term_sh_cancel(void *user) {
    return terminal_app_cancel_requested((const terminal_app_t *)user);
}

static int exec_command(terminal_app_t *app, char *line) {
    char *argv[TERM_MAX_ARGS];
    int argc = tokenize(line, argv, TERM_MAX_ARGS);
    if (argc == 0) return 0;

    char path[RAMFS_MAX_PATH_LEN];

    if (str_eq(argv[0], "ls")) {
        resolve_path(app, argc >= 2 ? argv[1] : ".", path, sizeof(path));
        if (!ramfs_is_dir(path)) {
            const ramfs_file_t *f = ramfs_lookup(path);
            if (!f) {
                print_error(app, "нет такого файла или каталога");
            } else {
                gconsole_putc(&app->console, '\n');
                gconsole_write(&app->console, f->name);
            }
        } else {
            const ramfs_file_t *files[RAMFS_MAX_ENTRIES];
            size_t n = ramfs_list_dir(path, files, RAMFS_MAX_ENTRIES);
            if (n == 0) {
                gconsole_write(&app->console, "\n(пусто)");
            } else {
                for (size_t i = 0; i < n; i++) {
                    gconsole_putc(&app->console, '\n');
                    if (files[i]->is_dir) gconsole_set_ink(&app->console, GFX_LIGHT_BLUE);
                    gconsole_write(&app->console, files[i]->name);
                    if (files[i]->is_dir) gconsole_write(&app->console, "/");
                    gconsole_set_ink(&app->console, app->console.fg);
                }
            }
        }

    } else if (str_eq(argv[0], "pwd")) {
        gconsole_putc(&app->console, '\n');
        gconsole_write(&app->console, app->cwd);

    } else if (str_eq(argv[0], "cd")) {
        resolve_path(app, argc >= 2 ? argv[1] : "~", path, sizeof(path));
        if (!ramfs_is_dir(path)) {
            print_error(app, "нет такого каталога");
        } else {
            str_copy(app->cwd, path, sizeof(app->cwd));
        }

    } else if (str_eq(argv[0], "mkdir")) {
        if (argc < 2) { print_error(app, "использование: mkdir <каталог>"); return 2; }
        resolve_path(app, argv[1], path, sizeof(path));
        return ramfs_mkdir(path) == 0 ? 0 : 1;

    } else if (str_eq(argv[0], "cat")) {
        if (argc < 2) { print_error(app, "использование: cat <файл>"); return 2; }
        resolve_path(app, argv[1], path, sizeof(path));
        const ramfs_file_t *f = ramfs_lookup(path);
        if (!f || f->is_dir) { print_error(app, "не найдено"); return 1; }
        gconsole_putc(&app->console, '\n');
        uint8_t chunk[256];
        size_t off = 0;
        for (;;) {
            long n = ramfs_read(path, off, chunk, sizeof(chunk));
            if (n <= 0) break;
            for (long i = 0; i < n; i++) {
                uint8_t c = chunk[i];
                /* управляющие байты (бинарные файлы) — точкой, не в консоль */
                gconsole_putc(&app->console,
                              (c < 32 && c != '\n' && c != '\t') || c == 127 ? '.' : (char)c);
            }
            off += (size_t)n;
        }

    } else if (str_eq(argv[0], "touch")) {
        if (argc < 2) { print_error(app, "использование: touch <файл>"); return 2; }
        resolve_path(app, argv[1], path, sizeof(path));
        int rc = ramfs_touch(path);
        gconsole_write(&app->console, "\nготово");
        return rc == 0 ? 0 : 1;

    } else if (str_eq(argv[0], "rm")) {
        int force = 0;
        int any = 0;
        for (int i = 1; i < argc; i++) {
            if (str_eq(argv[i], "-f") || str_eq(argv[i], "-rf") || str_eq(argv[i], "-fr"))
                force = 1;
            else
                any = 1;
        }
        if (!any) {
            if (force) return 0;
            print_error(app, "использование: rm [-f] <путь>");
            return 2;
        }
        int err = 0;
        for (int i = 1; i < argc; i++) {
            if (str_eq(argv[i], "-f") || str_eq(argv[i], "-rf") || str_eq(argv[i], "-fr"))
                continue;
            resolve_path(app, argv[i], path, sizeof(path));
            int rc = force ? ramfs_rm_force(path) : ramfs_rm(path);
            if (rc == -2) { print_error(app, "каталог не пуст"); err = 1; }
            else if (rc != 0) { print_error(app, "не удалось удалить"); err = 1; }
        }
        if (err) return 1;

    } else if (str_eq(argv[0], "mv")) {
        if (argc < 3) { print_error(app, "использование: mv <откуда> <куда>"); return 2; }
        char dst[RAMFS_MAX_PATH_LEN];
        resolve_path(app, argv[1], path, sizeof(path));
        resolve_path(app, argv[2], dst, sizeof(dst));
        if (ramfs_rename(path, dst) != 0) { print_error(app, "не удалось переместить"); return 1; }

    } else if (str_eq(argv[0], "edit")) {
        if (argc < 2) { print_error(app, "использование: edit <файл>"); return 2; }
        resolve_path(app, argv[1], path, sizeof(path));
        app->in_edit_mode = 1;
        editor_open(path);
        term_ed_render(app);
        return 0;

    } else if (str_eq(argv[0], "clear")) {
        gconsole_clear(&app->console);
        return 0;   /* без \n перед следующим промптом — экран и так пуст */

    } else if (str_eq(argv[0], "date")) {
        int y, mo, d, h, mi, s;
        hal_time_rtc(&y, &mo, &d, &h, &mi, &s);
        gconsole_putc(&app->console, '\n');
        write_padded(&app->console, (unsigned)y, 4);
        gconsole_putc(&app->console, '-');
        write_padded(&app->console, (unsigned)mo, 2);
        gconsole_putc(&app->console, '-');
        write_padded(&app->console, (unsigned)d, 2);
        gconsole_putc(&app->console, ' ');
        write_padded(&app->console, (unsigned)h, 2);
        gconsole_putc(&app->console, ':');
        write_padded(&app->console, (unsigned)mi, 2);
        gconsole_putc(&app->console, ':');
        write_padded(&app->console, (unsigned)s, 2);

    } else if (str_eq(argv[0], "uptime")) {
        unsigned long total = (unsigned long)(hal_time_ms() / 1000);
        unsigned int hh = (unsigned int)(total / 3600);
        unsigned int mm = (unsigned int)((total % 3600) / 60);
        unsigned int ss = (unsigned int)(total % 60);
        gconsole_putc(&app->console, '\n');
        write_padded(&app->console, hh, 2);
        gconsole_write(&app->console, "ч ");
        write_padded(&app->console, mm, 2);
        gconsole_write(&app->console, "м ");
        write_padded(&app->console, ss, 2);
        gconsole_write(&app->console, "с");

    } else if (str_eq(argv[0], "neofetch")) {
        gconsole_write(&app->console, "\nproshivkaOS NEXT ");
        gconsole_write(&app->console, PROSHIVKAOS_VERSION);
        gconsole_write(&app->console, "\nАРХ: ");
        gconsole_write(&app->console, hal_arch_name());
        gconsole_write(&app->console, "\nЦПУ: ");
        gconsole_write(&app->console, hal_cpu_name());
        gconsole_write(&app->console, "\nФС : RAMFS + ");
        gconsole_write(&app->console, ramfs_persist_state_name());

    } else if (str_eq(argv[0], "echo")) {
        gconsole_putc(&app->console, '\n');
        for (int i = 1; i < argc; i++) {
            if (i > 1) gconsole_putc(&app->console, ' ');
            gconsole_write(&app->console, argv[i]);
        }

    } else if (str_eq(argv[0], "df")) {
        uint32_t free_b = 0, total_b = 0;
        ramfs_space(&free_b, &total_b);
        size_t used_entries = 1; /* корень "/" */
        uint32_t ram_bytes = 0;
        ramfs_walk_stats("/", &used_entries, &ram_bytes);

        if (total_b > 0) {
            uint32_t used_b = total_b - free_b;
            gconsole_write(&app->console, "\nДИСК  : ВСЕГО ");
            write_size_human(&app->console, total_b);
            gconsole_write(&app->console, "  ЗАНЯТО ");
            write_size_human(&app->console, used_b);
            gconsole_write(&app->console, "  СВОБОДНО ");
            write_size_human(&app->console, free_b);
        } else {
            gconsole_write(&app->console, "\nДИСК  : НЕТ (ТОЛЬКО RAMFS)");
        }
        gconsole_write(&app->console, "\nRAMFS : ");
        write_size_human(&app->console, ram_bytes);
        gconsole_write(&app->console, " ЗАНЯТО, ");
        write_uint(&app->console, (uint32_t)used_entries);
        gconsole_write(&app->console, "/");
        write_uint(&app->console, RAMFS_MAX_ENTRIES);
        gconsole_write(&app->console, " ЗАПИСЕЙ");
        gconsole_write(&app->console, "\nСТАТУС: ");
        gconsole_write(&app->console, ramfs_persist_state_name());

    } else if (str_eq(argv[0], "fsinfo")) {
        gconsole_write(&app->console, "\nRAMFS + ");
        gconsole_write(&app->console, ramfs_persist_state_name());
        if (ramfs_persist_errors()) {
            gconsole_write(&app->console, "\nошибки: ");
            write_padded(&app->console, ramfs_persist_errors(), 1);
        }

    } else if (str_eq(argv[0], "apps")) {
        size_t n = app_count();
        if (n == 0) {
            gconsole_write(&app->console, "\nнет зарегистрированных программ");
        } else {
            for (size_t i = 0; i < n; i++) {
                const pos_app_desc_t *a = app_get(i);
                gconsole_write(&app->console, "\n  ");
                gconsole_write(&app->console, a->name);
                if (a->desc && a->desc[0]) {
                    gconsole_write(&app->console, " - ");
                    gconsole_write(&app->console, a->desc);
                }
            }
        }

    } else if (str_eq(argv[0], "cc") || str_eq(argv[0], "c++") ||
               str_eq(argv[0], "cxx") || str_eq(argv[0], "g++")) {
        int cpp_mode = !str_eq(argv[0], "cc");
        if (argc < 2) {
            print_error(app, cpp_mode
                ? "использование: c++ <file.cpp> [-o out.pbin] | c++ -r <file.cpp>"
                : "использование: cc <file.c> [-o out.pbin] | cc -r <file.c>");
        } else if (str_eq(argv[1], "-r")) {
            if (argc < 3) {
                print_error(app, cpp_mode
                    ? "использование: c++ -r <file.cpp> [args...]"
                    : "использование: cc -r <file.c> [args...]");
            } else {
                resolve_path(app, argv[2], path, sizeof(path));
                pos_console_ops_t prev;
                term_bind_console(app, &prev);
                gconsole_putc(&app->console, '\n');
                if (cpp_mode) poscxx_compile_and_run(path, argc - 2, &argv[2]);
                else          poscc_compile_and_run(path, argc - 2, &argv[2]);
                term_unbind_console(&prev);
            }
        } else {
            char out_path[RAMFS_MAX_PATH_LEN];
            resolve_path(app, argv[1], path, sizeof(path));
            if (argc >= 4 && str_eq(argv[2], "-o")) {
                resolve_path(app, argv[3], out_path, sizeof(out_path));
            } else {
                make_pbin_path(path, out_path, sizeof(out_path));
            }
            pos_console_ops_t prev;
            term_bind_console(app, &prev);
            gconsole_putc(&app->console, '\n');
            int rc = cpp_mode ? poscxx_compile_file(path, out_path)
                              : poscc_compile_file(path, out_path);
            if (rc == 0) {
                gconsole_write(&app->console, "собрано: ");
                gconsole_write(&app->console, out_path);
            }
            term_unbind_console(&prev);
        }

    } else if (str_eq(argv[0], "pkg")) {
        pos_console_ops_t prev;
        term_bind_console(app, &prev);
        gconsole_putc(&app->console, '\n');
        if (argc >= 3 && str_eq(argv[1], "install")) {
            resolve_path(app, argv[2], path, sizeof(path));
            if (ramfs_lookup(path)) {
                char *new_argv[4] = { argv[0], argv[1], path, 0 };
                pkg_cmd(3, new_argv);
            } else {
                pkg_cmd(argc, argv);
            }
        } else {
            pkg_cmd(argc, argv);
        }
        term_unbind_console(&prev);

    } else if (str_eq(argv[0], "zip")) {
        int i = 1, recursive = 0;
        if (i < argc && str_eq(argv[i], "-r")) { recursive = 1; i++; }
        if (argc - i < 2) {
            print_error(app, "использование: zip [-r] <архив.zip> <файл|каталог...>");
            return 2;
        }
        static char z_archive[RAMFS_MAX_PATH_LEN];
        static char z_resolved[TERM_MAX_ARGS][RAMFS_MAX_PATH_LEN];
        const char *z_paths[TERM_MAX_ARGS];
        const char *z_names[TERM_MAX_ARGS];
        resolve_path(app, argv[i], z_archive, sizeof(z_archive));
        int count = 0;
        for (int k = i + 1; k < argc && count < TERM_MAX_ARGS; k++) {
            resolve_path(app, argv[k], z_resolved[count], sizeof(z_resolved[count]));
            z_paths[count] = z_resolved[count];
            z_names[count] = argv[k];
            count++;
        }
        pos_console_ops_t prev;
        term_bind_console(app, &prev);
        gconsole_putc(&app->console, '\n');
        zip_create(z_archive, count, z_paths, z_names, recursive);
        term_unbind_console(&prev);

    } else if (str_eq(argv[0], "unzip")) {
        int list_only = 0, overwrite = 0, i = 1;
        while (i < argc && argv[i][0] == '-' && argv[i][1]) {
            if (str_eq(argv[i], "-l"))      list_only = 1;
            else if (str_eq(argv[i], "-o")) overwrite = 1;
            else break;
            i++;
        }
        if (i >= argc) {
            print_error(app, "использование: unzip [-l] [-o] <архив.zip> [каталог]");
            return 2;
        }
        static char z_archive[RAMFS_MAX_PATH_LEN];
        static char z_dest[RAMFS_MAX_PATH_LEN];
        resolve_path(app, argv[i], z_archive, sizeof(z_archive));
        resolve_path(app, i + 1 < argc ? argv[i + 1] : ".", z_dest, sizeof(z_dest));
        pos_console_ops_t prev;
        term_bind_console(app, &prev);
        gconsole_putc(&app->console, '\n');
        unzip_extract(z_archive, z_dest, list_only, overwrite);
        term_unbind_console(&prev);

    } else if (str_eq(argv[0], "run")) {
        if (argc < 2) {
            print_error(app, "использование: run <программа|файл.pbin> [аргументы...]");
        } else if (app_find(argv[1])) {
            run_term_registered_app(app, argv[1], argc - 1, &argv[1]);
        } else {
            resolve_path(app, argv[1], path, sizeof(path));
            pos_console_ops_t prev;
            term_bind_console(app, &prev);
            if (poscc_is_pbin(path) || resolve_bin_pbin(argv[1], path, sizeof(path))) {
                gconsole_putc(&app->console, '\n');
                poscc_exec_file(path, argc - 1, &argv[1]);
                term_unbind_console(&prev);
            } else {
                term_unbind_console(&prev);
                print_error(app, "программа не найдена");
            }
        }

    } else if (str_eq(argv[0], "sh")) {
        if (argc < 2) {
            print_error(app, "использование: sh <файл.sh> [аргументы...] | sh -c <команда>");
            return 2;
        }
        g_term_sh.user = app;
        if (str_eq(argv[1], "-c")) {
            if (argc < 3) {
                print_error(app, "использование: sh -c <команда>");
                return 2;
            }
            return sh_eval_line(&g_term_sh, argv[2]);
        }
        resolve_path(app, argv[1], path, sizeof(path));
        return sh_run_file(&g_term_sh, path, argc - 1, (const char **)&argv[1]);

    } else if (str_eq(argv[0], "cmake")) {
        buildsys_ctx_t bc = {
            app, app->cwd, term_sh_print, term_sh_exec_line, term_sh_resolve, term_sh_cancel
        };
        return cmake_main(&bc, argc, argv);

    } else if (str_eq(argv[0], "ninja")) {
        buildsys_ctx_t bc = {
            app, app->cwd, term_sh_print, term_sh_exec_line, term_sh_resolve, term_sh_cancel
        };
        return ninja_main(&bc, argc, argv);

    } else if (str_eq(argv[0], "help")) {
        gconsole_write(&app->console, "\nls cd pwd mkdir cat touch rm mv edit echo");
        gconsole_write(&app->console, "\nclear date uptime neofetch df fsinfo apps cc pkg run sh cmake ninja help");
        gconsole_write(&app->console, "\nzip unzip");
        if (ext_help) {
            gconsole_putc(&app->console, '\n');
            gconsole_write(&app->console, ext_help);
        }

    } else if (ext_cmd && ext_cmd(app, argc, argv)) {
        /* выполнена внешней командой (сеть) */

    } else if (app_find(argv[0])) {
        run_term_registered_app(app, argv[0], argc, argv);

    } else {
        resolve_path(app, argv[0], path, sizeof(path));
        pos_console_ops_t prev;
        term_bind_console(app, &prev);
        if (poscc_is_pbin(path) || resolve_bin_pbin(argv[0], path, sizeof(path))) {
            gconsole_putc(&app->console, '\n');
            poscc_exec_file(path, argc, argv);
            term_unbind_console(&prev);
        } else if (sh_is_script_file(path)) {
            term_unbind_console(&prev);
            g_term_sh.user = app;
            return sh_run_file(&g_term_sh, path, argc, (const char **)argv);
        } else {
            term_unbind_console(&prev);
            print_error(app, "неизвестная команда");
            return 127;
        }
    }
    return 0;
}

static int run_command(terminal_app_t *app, char *line) {
    char *redir_file = 0;
    int append = 0;
    int has_redir = split_redirect(line, &redir_file, &append);
    if (has_redir < 0) {
        print_error(app, "ошибка синтаксиса: ожидается файл после >");
        return 2;
    }
    if (has_redir == 0) {
        return exec_command(app, line);
    }

    char redir_path[RAMFS_MAX_PATH_LEN];
    resolve_path(app, redir_file, redir_path, sizeof(redir_path));

    redir_cap_t cap = { g_redir_buf, 0, sizeof(g_redir_buf) };
    gconsole_set_capture(&app->console, redir_capture_putc, &cap);
    int rc = exec_command(app, line);
    gconsole_set_capture(&app->console, 0, 0);

    size_t start = 0;
    if (cap.len > 0 && cap.buf[0] == '\n') start = 1;
    size_t out_len = cap.len - start;
    if (out_len > 0 && cap.buf[start + out_len - 1] != '\n' && cap.len < cap.cap) {
        cap.buf[start + out_len] = '\n';
        out_len++;
    }

    if (ramfs_is_dir(redir_path)) {
        print_error(app, "это каталог");
        return 1;
    }

    int wr = -1;
    if (append) {
        size_t cur_len = 0;
        const ramfs_file_t *ef = ramfs_lookup(redir_path);
        if (ef) {
            long r = ramfs_read(redir_path, 0, g_redir_merge, sizeof(g_redir_merge));
            if (r > 0) cur_len = (size_t)r;
        } else {
            ramfs_touch(redir_path);
        }
        size_t copy_len = out_len;
        if (cur_len + copy_len > sizeof(g_redir_merge))
            copy_len = sizeof(g_redir_merge) - cur_len;
        for (size_t i = 0; i < copy_len; i++)
            g_redir_merge[cur_len + i] = cap.buf[start + i];
        wr = ramfs_write(redir_path, g_redir_merge, cur_len + copy_len);
    } else {
        ramfs_touch(redir_path);
        wr = ramfs_write(redir_path, cap.buf + start, out_len);
    }

    if (wr != 0) {
        print_error(app, "ошибка записи");
        return 1;
    }
    return rc;
}

void terminal_app_init(terminal_app_t *app, const gui_window_t *win) {
    terminal_app_init_colors(app, win, GFX_BLACK, GFX_WHITE);
}

void terminal_app_init_colors(terminal_app_t *app, const gui_window_t *win,
                               uint8_t fg, uint8_t bg) {
    gconsole_init(&app->console, win, fg, bg);
    app->line_len = 0;
    app->in_edit_mode = 0;
    app->edit_total = 0;
    app->busy = 0;
    app->cancel = 0;
    app->raw = 0;
    app->rq_head = app->rq_tail = 0;

    ramfs_mkdir(TERM_HOME_DIR);
    str_copy(app->cwd, TERM_HOME_DIR, sizeof(app->cwd));
    apps_builtin_init();

    sh_env_init(&g_term_sh);
    g_term_sh.user         = app;
    g_term_sh.exec_line    = term_sh_exec_line;
    g_term_sh.print        = term_sh_print;
    g_term_sh.sleep_ms     = term_sh_sleep;
    g_term_sh.resolve_path = term_sh_resolve;
    g_term_sh.check_cancel = term_sh_cancel;

    gconsole_write(&app->console, "Терминал proshivkaOS");
    print_prompt(app);
}

/* ---------------- Автодополнение по Tab ---------------- */

static const char *const TERM_CMDS[] = {
    "ls", "cd", "pwd", "mkdir", "cat", "touch", "rm", "mv", "edit", "clear",
    "date", "uptime", "neofetch", "df", "fsinfo", "echo", "apps", "cc", "c++", "cxx", "g++", "pkg", "run", "sh", "cmake", "ninja", "help",
    "zip", "unzip",
    "ifconfig", "arping", "ping", "dhcp", "udpsend", "nslookup", "http", "https", "wget", "git", "ssh",
    "wifiprobe", "wifiprepare", "wifistart", "wifirx", "wifichan",
};
#define TERM_LOCAL_CMD_COUNT 29
#define TERM_ALL_CMD_COUNT   (sizeof(TERM_CMDS) / sizeof(TERM_CMDS[0]))

static const char *const TERM_FILE_CMDS[] = { "ls", "cd", "cat", "edit", "touch", "mkdir" };

static int starts_with(const char *s, const char *prefix, size_t plen) {
    for (size_t i = 0; i < plen; i++)
        if (s[i] != prefix[i] || !s[i]) return 0;
    return 1;
}

static int word_eq(const char *w, size_t wlen, const char *b) {
    return str_len(b) == wlen && starts_with(b, w, wlen);
}

static int is_file_cmd(const char *w, size_t wlen) {
    for (size_t i = 0; i < sizeof(TERM_FILE_CMDS) / sizeof(TERM_FILE_CMDS[0]); i++)
        if (word_eq(w, wlen, TERM_FILE_CMDS[i])) return 1;
    return 0;
}

static void append_byte_to_line(terminal_app_t *app, char ch) {
    if (app->line_len < TERM_LINE_BUF - 1) {
        app->line[app->line_len++] = ch;
        gconsole_putc(&app->console, ch);
    }
}

static void autocomplete(terminal_app_t *app) {
    size_t len = app->line_len;
    size_t ws = len;
    while (ws > 0 && app->line[ws - 1] != ' ') ws--;
    size_t plen = len - ws;

    int first = 1;
    size_t a = 0;
    while (a < ws && app->line[a] == ' ') a++;
    if (a < ws) first = 0;

    if (!first) {
        size_t b = a;
        while (b < len && app->line[b] != ' ') b++;
        if (!is_file_cmd(app->line + a, b - a)) return;
    }

    const char *m[64];
    static char bin_names[64][RAMFS_MAX_NAME_LEN];
    size_t n = 0;
    if (first) {
        size_t ncmds = ext_cmd ? TERM_ALL_CMD_COUNT : TERM_LOCAL_CMD_COUNT;
        for (size_t i = 0; i < ncmds && n < 64; i++)
            if (starts_with(TERM_CMDS[i], app->line + ws, plen)) m[n++] = TERM_CMDS[i];

        size_t ac = app_count();
        for (size_t i = 0; i < ac && n < 64; i++) {
            const pos_app_desc_t *ad = app_get(i);
            if (!ad || !starts_with(ad->name, app->line + ws, plen)) continue;
            int dup = 0;
            for (size_t j = 0; j < n; j++) if (str_eq(m[j], ad->name)) { dup = 1; break; }
            if (!dup) m[n++] = ad->name;
        }

        const ramfs_file_t *bins[RAMFS_MAX_ENTRIES];
        size_t bn = ramfs_list_dir("/bin", bins, RAMFS_MAX_ENTRIES);
        size_t bidx = 0;
        for (size_t i = 0; i < bn && n < 64 && bidx < 64; i++) {
            if (bins[i]->is_dir) continue;
            size_t nl = str_len(bins[i]->name);
            if (nl > 5 && str_eq(bins[i]->name + nl - 5, ".pbin")) {
                size_t stem = nl - 5;
                if (stem >= RAMFS_MAX_NAME_LEN) stem = RAMFS_MAX_NAME_LEN - 1;
                for (size_t k = 0; k < stem; k++) bin_names[bidx][k] = bins[i]->name[k];
                bin_names[bidx][stem] = '\0';
                if (starts_with(bin_names[bidx], app->line + ws, plen)) {
                    int dup = 0;
                    for (size_t j = 0; j < n; j++) if (str_eq(m[j], bin_names[bidx])) { dup = 1; break; }
                    if (!dup) { m[n++] = bin_names[bidx]; bidx++; }
                }
            }
        }
    } else {
        const ramfs_file_t *files[RAMFS_MAX_ENTRIES];
        size_t fn = ramfs_list_dir(app->cwd, files, RAMFS_MAX_ENTRIES);
        for (size_t i = 0; i < fn && n < 64; i++)
            if (starts_with(files[i]->name, app->line + ws, plen)) m[n++] = files[i]->name;
    }
    if (!n) return;

    size_t common = str_len(m[0]);
    for (size_t k = 1; k < n; k++) {
        size_t l = 0;
        while (m[0][l] && m[k][l] == m[0][l]) l++;
        if (l < common) common = l;
    }

    if (common > plen) {
        for (size_t i = plen; i < common; i++) append_byte_to_line(app, m[0][i]);
        if (n == 1) append_byte_to_line(app, ' ');
        return;
    }
    if (n == 1) {
        if (app->line_len == 0 || app->line[app->line_len - 1] != ' ')
            append_byte_to_line(app, ' ');
        return;
    }

    gconsole_putc(&app->console, '\n');
    for (size_t k = 0; k < n; k++) {
        if (k) gconsole_write(&app->console, "  ");
        gconsole_write(&app->console, m[k]);
    }
    app->line[app->line_len] = '\0';
    print_prompt(app);
    gconsole_write(&app->console, app->line);
}

void terminal_app_handle_char(terminal_app_t *app, char c) {
    terminal_app_handle_key(app, (unsigned char)c);
}

void terminal_app_handle_key(terminal_app_t *app, int key) {
    if (key < 0) return;

    if (app->in_edit_mode) {
        if (!editor_handle_key(key)) {
            app->in_edit_mode = 0;
            app->line_len = 0;
            gconsole_clear(&app->console);
            print_prompt(app);
        } else {
            term_ed_render(app);
        }
        return;
    }

    /* Коды HAL_KEY_* лежат в 0x100..0x10F и символами не являются. */
    if (key >= 0x100 && key < 0x110) return;
    uint32_t cp = (uint32_t)key;

    /* Идёт команда: ввод не принимаем, только Ctrl+C (код 3) её прерывает. */
    if (app->busy) {
        if (app->raw) {
            /* Команде (ssh) нужны байты, а не символы. */
            char enc[4];
            int n = utf8_encode(cp, enc);
            for (int k = 0; k < n; k++)
                if (app->rq_tail - app->rq_head < sizeof app->rq)
                    app->rq[app->rq_tail++ % sizeof app->rq] = (uint8_t)enc[k];
        } else if (cp == 3) {
            app->cancel = 1;
        }
        return;
    }

    if (cp == '\t') {
        if (!app->in_edit_mode) autocomplete(app);
        return;
    }

    if (cp == '\r') cp = '\n';

    if (cp == '\n') {
        app->line[app->line_len] = '\0';

        if (app->in_edit_mode) {
            if (str_eq(app->line, ".")) {
                ramfs_write(app->edit_filename, app->edit_buf, app->edit_total);
                app->in_edit_mode = 0;
                gconsole_write(&app->console, "\nсохранено");
            } else {
                size_t len = str_len(app->line);
                if (app->edit_total + len + 1 < RAMFS_MAX_FILE_SIZE) {
                    for (size_t i = 0; i < len; i++)
                        app->edit_buf[app->edit_total++] = app->line[i];
                    app->edit_buf[app->edit_total++] = '\n';
                }
                gconsole_putc(&app->console, '\n');
            }
        } else {
            g_term_sh.user = app;
            g_term_sh.exit_requested = 0;
            sh_eval_line(&g_term_sh, app->line);
        }

        app->line_len = 0;
        if (!app->in_edit_mode) print_prompt(app);
        else gconsole_write(&app->console, "\n. ");

    } else if (cp == '\b' || cp == 127) {
        /* Стираем символ целиком: в UTF-8 буква — несколько байт, а на
           экране это одна клетка. */
        if (app->line_len > 0) {
            app->line_len = utf8_prev(app->line, app->line_len, app->line_len);
            gconsole_putcp(&app->console, '\b');
        }

    } else if (cp >= 32) {
        char enc[4];
        int n = utf8_encode(cp, enc);
        /* Влезает целиком или не берём вовсе — половина буквы в строке
           дала бы битый UTF-8. */
        if (n > 0 && app->line_len + n < TERM_LINE_BUF) {
            for (int k = 0; k < n; k++) app->line[app->line_len++] = enc[k];
            gconsole_putcp(&app->console, cp);
        }
    }
}
