/* apps/app_runtime.c — ядровая реализация таблицы pos_api_t и реестра
 * приложений (apps/app_registry.h).
 *
 * Архитектурно-независимый слой: работает одинаково во всех профилях
 * (text, gui, touch) и на всех архитектурах (x86, x86_64, arm64).
 */
#include "app_registry.h"
#include "hal.h"
#include "hal_time.h"
#include "ramfs.h"

static int str_eq(const char *a, const char *b) {
    if (!a || !b) return 0;
    while (*a && *b) {
        if (*a != *b) return 0;
        a++; b++;
    }
    return *a == *b;
}

static void str_copy(char *dst, const char *src, size_t max) {
    if (!dst || max == 0) return;
    if (!src) { dst[0] = '\0'; return; }
    size_t i = 0;
    while (src[i] && i < max - 1) {
        dst[i] = src[i];
        i++;
    }
    dst[i] = '\0';
}

/* ---------------- Консольные операции по умолчанию ---------------- */

static void noop_print(const char *s) { (void)s; }
static void noop_putc(char c) { (void)c; }
static int  noop_getc(void) { return -1; }
static char noop_getc_blocking(void) { return 0; }
static void noop_clear(void) {}
static void noop_goto_xy(int row, int col) { (void)row; (void)col; }
static void noop_set_color(uint8_t fg, uint8_t bg) { (void)fg; (void)bg; }
static void noop_reset_color(void) {}

static pos_api_t g_api;

/* ---------------- Обёртки над RamFS ---------------- */

static int rt_fs_exists(const char *path) {
    if (!path) return 0;
    return ramfs_lookup(path) != 0 ? 1 : 0;
}

static int rt_fs_is_dir(const char *path) {
    if (!path) return 0;
    return ramfs_is_dir(path);
}

static long rt_fs_size(const char *path) {
    if (!path) return -1;
    const ramfs_file_t *f = ramfs_lookup(path);
    if (!f || f->is_dir) return -1;
    return (long)f->size;
}

static long rt_fs_read(const char *path, size_t off, void *buf, size_t len) {
    if (!path || !buf) return -1;
    return ramfs_read(path, off, buf, len);
}

static int rt_fs_write(const char *path, const void *data, size_t len) {
    if (!path || (!data && len > 0)) return -1;
    return ramfs_write(path, (const char *)data, len);
}

static int rt_fs_touch(const char *path) {
    if (!path) return -1;
    return ramfs_touch(path);
}

static int rt_fs_mkdir(const char *path) {
    if (!path) return -1;
    return ramfs_mkdir(path);
}

static size_t rt_fs_list(const char *dir_path, pos_dirent_t *out, size_t max) {
    if (!dir_path || !out || max == 0) return 0;
    const ramfs_file_t *entries[RAMFS_MAX_ENTRIES];
    size_t limit = max < RAMFS_MAX_ENTRIES ? max : RAMFS_MAX_ENTRIES;
    size_t n = ramfs_list_dir(dir_path, entries, limit);
    for (size_t i = 0; i < n; i++) {
        str_copy(out[i].name, entries[i]->name, POS_NAME_MAX);
        str_copy(out[i].path, entries[i]->path, POS_PATH_MAX);
        out[i].size = entries[i]->size;
        out[i].is_dir = entries[i]->is_dir;
    }
    return n;
}

static void rt_fs_space(uint32_t *free_bytes, uint32_t *total_bytes) {
    ramfs_space(free_bytes, total_bytes);
}

static int rt_fs_rm(const char *path) {
    if (!path) return -1;
    return ramfs_rm(path);
}

static int rt_fs_rename(const char *old_path, const char *new_path) {
    if (!old_path || !new_path) return -1;
    return ramfs_rename(old_path, new_path);
}

static int rt_fs_stream_begin(const char *path) {
    if (!path) return -1;
    return ramfs_stream_begin(path);
}

static int rt_fs_stream_write(const void *data, size_t len) {
    return ramfs_stream_write(data, len);
}

static int rt_fs_stream_end(void) {
    return ramfs_stream_end();
}

static void rt_fs_stream_abort(void) {
    ramfs_stream_abort();
}

/* ---------------- Время ---------------- */

static uint64_t rt_uptime_s(void) {
    return hal_time_ms() / 1000u;
}

/* ---------------- Системная информация ---------------- */

static const char *rt_os_version(void) {
    return PROSHIVKAOS_VERSION;
}

static int rt_gfx_unavailable(void) { return 0; }

/* ---------------- Инициализация и доступ к pos_api_t ---------------- */

static pos_api_t g_api = {
    .version       = POS_API_VERSION,
    .size          = sizeof(pos_api_t),

    .print         = noop_print,
    .putc          = noop_putc,
    .getc          = noop_getc,
    .getc_blocking = noop_getc_blocking,
    .clear         = noop_clear,
    .goto_xy       = noop_goto_xy,
    .set_color     = noop_set_color,
    .reset_color   = noop_reset_color,

    .alloc         = hal_mem_alloc,
    .free          = hal_mem_free,
    .mem_used      = hal_mem_used,
    .mem_total     = hal_mem_total,

    .time_ms       = hal_time_ms,
    .time_us       = hal_time_us,
    .sleep_ms      = hal_time_delay_ms,
    .rtc           = hal_time_rtc,

    .fs_exists     = rt_fs_exists,
    .fs_is_dir     = rt_fs_is_dir,
    .fs_size       = rt_fs_size,
    .fs_read       = rt_fs_read,
    .fs_write      = rt_fs_write,
    .fs_touch      = rt_fs_touch,
    .fs_mkdir      = rt_fs_mkdir,
    .fs_list       = rt_fs_list,
    .fs_space      = rt_fs_space,

    .yield         = hal_thread_yield,
    .os_version    = rt_os_version,
    .arch_name     = hal_arch_name,
    .cpu_name      = hal_cpu_name,
    .board_name    = hal_board_name,

    .gfx_available = rt_gfx_unavailable,
    .gfx_width     = 0,
    .gfx_height    = 0,
    .gfx_clear     = 0,
    .gfx_put_pixel = 0,
    .gfx_fill_rect = 0,
    .gfx_draw_rect = 0,
    .gfx_draw_string = 0,
    .gfx_present   = 0,
    .input_poll    = 0,
    .fs_rm         = rt_fs_rm,
    .fs_rename     = rt_fs_rename,
    .uptime_s      = rt_uptime_s,
    .fs_stream_begin = rt_fs_stream_begin,
    .fs_stream_write = rt_fs_stream_write,
    .fs_stream_end   = rt_fs_stream_end,
    .fs_stream_abort = rt_fs_stream_abort
};

const pos_api_t *pos_api_get(void) {
    return &g_api;
}

void app_runtime_set_console(const pos_console_ops_t *ops) {
    if (!ops) {
        g_api.print         = noop_print;
        g_api.putc          = noop_putc;
        g_api.getc          = noop_getc;
        g_api.getc_blocking = noop_getc_blocking;
        g_api.clear         = noop_clear;
        g_api.goto_xy       = noop_goto_xy;
        g_api.set_color     = noop_set_color;
        g_api.reset_color   = noop_reset_color;
        return;
    }
    g_api.print         = ops->print         ? ops->print         : noop_print;
    g_api.putc          = ops->putc          ? ops->putc          : noop_putc;
    g_api.getc          = ops->getc          ? ops->getc          : noop_getc;
    g_api.getc_blocking = ops->getc_blocking ? ops->getc_blocking : noop_getc_blocking;
    g_api.clear         = ops->clear         ? ops->clear         : noop_clear;
    g_api.goto_xy       = ops->goto_xy       ? ops->goto_xy       : noop_goto_xy;
    g_api.set_color     = ops->set_color     ? ops->set_color     : noop_set_color;
    g_api.reset_color   = ops->reset_color   ? ops->reset_color   : noop_reset_color;
}

void app_runtime_get_console(pos_console_ops_t *out) {
    if (!out) return;
    out->print         = g_api.print;
    out->putc          = g_api.putc;
    out->getc          = g_api.getc;
    out->getc_blocking = g_api.getc_blocking;
    out->clear         = g_api.clear;
    out->goto_xy       = g_api.goto_xy;
    out->set_color     = g_api.set_color;
    out->reset_color   = g_api.reset_color;
}

void app_runtime_set_gfx(const pos_gfx_ops_t *ops) {
    if (!ops) {
        g_api.gfx_available   = rt_gfx_unavailable;
        g_api.gfx_width       = 0;
        g_api.gfx_height      = 0;
        g_api.gfx_clear       = 0;
        g_api.gfx_put_pixel   = 0;
        g_api.gfx_fill_rect   = 0;
        g_api.gfx_draw_rect   = 0;
        g_api.gfx_draw_string = 0;
        g_api.gfx_present     = 0;
        g_api.input_poll      = 0;
        return;
    }
    g_api.gfx_available   = ops->gfx_available   ? ops->gfx_available : rt_gfx_unavailable;
    g_api.gfx_width       = ops->gfx_width;
    g_api.gfx_height      = ops->gfx_height;
    g_api.gfx_clear       = ops->gfx_clear;
    g_api.gfx_put_pixel   = ops->gfx_put_pixel;
    g_api.gfx_fill_rect   = ops->gfx_fill_rect;
    g_api.gfx_draw_rect   = ops->gfx_draw_rect;
    g_api.gfx_draw_string = ops->gfx_draw_string;
    g_api.gfx_present     = ops->gfx_present;
    g_api.input_poll      = ops->input_poll;
}

/* ---------------- Реестр приложений ---------------- */

static pos_app_desc_t g_registry[POS_APP_MAX_REGISTERED];
static size_t g_registry_count = 0;
static int g_builtin_inited = 0;

int app_register(const char *name, const char *desc, pos_app_main_t entry) {
    if (!name || !name[0] || !entry) return -1;
    for (size_t i = 0; i < g_registry_count; i++) {
        if (str_eq(g_registry[i].name, name)) {
            g_registry[i].desc = desc ? desc : "";
            g_registry[i].entry = entry;
            return 0;
        }
    }
    if (g_registry_count >= POS_APP_MAX_REGISTERED) return -1;
    g_registry[g_registry_count].name  = name;
    g_registry[g_registry_count].desc  = desc ? desc : "";
    g_registry[g_registry_count].entry = entry;
    g_registry_count++;
    return 0;
}

size_t app_count(void) {
    return g_registry_count;
}

const pos_app_desc_t *app_get(size_t index) {
    if (index >= g_registry_count) return 0;
    return &g_registry[index];
}

const pos_app_desc_t *app_find(const char *name) {
    if (!name) return 0;
    for (size_t i = 0; i < g_registry_count; i++) {
        if (str_eq(g_registry[i].name, name)) return &g_registry[i];
    }
    return 0;
}

int app_run(const char *name, int argc, char **argv) {
    const pos_app_desc_t *app = app_find(name);
    if (!app || !app->entry) return -1;
    return app->entry(argc, argv);
}

int hello_app_main(int argc, char **argv);
int install_app_main(int argc, char **argv);

void apps_builtin_init(void) {
    if (g_builtin_inited) return;
    g_builtin_inited = 1;
    app_register("hello", "primer programmy na app_api.h", hello_app_main);
    app_register("install", "ustanovщик sistemy na disk", install_app_main);
}
