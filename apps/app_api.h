/* apps/app_api.h — публичный API (SDK / ABI) для сторонних программ proshivkaOS.
 *
 * Заголовок полностью самодостаточен: он подключает только стандартные
 * freestanding-заголовки компилятора (<stdint.h>, <stddef.h>) и НЕ зависит
 * от внутренних заголовков ядра (hal.h, ramfs.h, hal_gfx.h).
 *
 * Два режима использования:
 *   1. Встроенное приложение (внутри дерева ядра):
 *      подключает "app_api.h", реализует точку входа и регистрируется через
 *      app_register() в реестре приложений (apps/app_registry.h). Все вызовы
 *      идут через глобальную таблицу pos_api_get().
 *
 *   2. Стороннее / автономное приложение (-DPOS_APP_STANDALONE):
 *      компилируется отдельно от ядра, получает указатель const pos_api_t *api
 *      в точке входа pos_app_entry(api, argc, argv) и работает через ту же
 *      таблицу функций без прямой линковки с символами ядра.
 *
 * Обратная совместимость: базовые функции app_print / app_putc / app_getc /
 * app_alloc / app_yield и сигнатура app_main(void) сохранены без изменений.
 */
#ifndef PROSHIVKAOS_APP_API_H
#define PROSHIVKAOS_APP_API_H

#include <stdint.h>
#include <stddef.h>

/* Версия ABI: старшие 16 бит — major, младшие 16 бит — minor (1.0). */
#define POS_API_VERSION 0x00010000u

#define POS_NAME_MAX 32
#define POS_PATH_MAX 96

/* Цвета консоли и базовой графической палитры (совпадают с 16 цветами VGA). */
enum {
    POS_COLOR_BLACK         = 0,
    POS_COLOR_BLUE          = 1,
    POS_COLOR_GREEN         = 2,
    POS_COLOR_CYAN          = 3,
    POS_COLOR_RED           = 4,
    POS_COLOR_MAGENTA       = 5,
    POS_COLOR_BROWN         = 6,
    POS_COLOR_LIGHT_GREY    = 7,
    POS_COLOR_DARK_GREY     = 8,
    POS_COLOR_LIGHT_BLUE    = 9,
    POS_COLOR_LIGHT_GREEN   = 10,
    POS_COLOR_LIGHT_CYAN    = 11,
    POS_COLOR_LIGHT_RED     = 12,
    POS_COLOR_LIGHT_MAGENTA = 13,
    POS_COLOR_YELLOW        = 14,
    POS_COLOR_WHITE         = 15
};

/* Специальные клавиши, возвращаемые app_getc_nb(). */
enum {
    POS_KEY_UP = 0x100,
    POS_KEY_DOWN,
    POS_KEY_LEFT,
    POS_KEY_RIGHT,
    POS_KEY_HOME,
    POS_KEY_END,
    POS_KEY_DEL,
    POS_KEY_PAGE_UP,
    POS_KEY_PAGE_DOWN
};

/* События указателя / клавиатуры для графических программ. */
enum {
    POS_EV_NONE = 0,
    POS_EV_KEY,
    POS_EV_POINTER_DOWN,
    POS_EV_POINTER_MOVE,
    POS_EV_POINTER_UP
};

typedef struct {
    char   name[POS_NAME_MAX];
    char   path[POS_PATH_MAX];
    size_t size;
    int    is_dir;
} pos_dirent_t;

typedef struct {
    int type;
    int x;
    int y;
    int pressed;
    int key;
} pos_input_event_t;

/* Версионированная таблица системных вызовов (ABI) для сторонних программ.
 * Поля добавляются только в конец структуры; size и version позволяют
 * приложению проверять наличие новых возможностей во время выполнения. */
typedef struct pos_api {
    uint32_t version;
    uint32_t size;

    /* --- Консоль и текстовый ввод-вывод --- */
    void (*print)(const char *s);
    void (*putc)(char c);
    int  (*getc)(void);           /* неблокирующий: -1 если пусто, иначе ASCII/POS_KEY_* */
    char (*getc_blocking)(void);
    void (*clear)(void);
    void (*goto_xy)(int row, int col);
    void (*set_color)(uint8_t fg, uint8_t bg);
    void (*reset_color)(void);

    /* --- Память --- */
    void  *(*alloc)(size_t size);
    void   (*free)(void *ptr);
    size_t (*mem_used)(void);
    size_t (*mem_total)(void);

    /* --- Время и таймеры --- */
    uint64_t (*time_ms)(void);
    uint64_t (*time_us)(void);
    void     (*sleep_ms)(uint32_t ms);
    void     (*rtc)(int *year, int *month, int *day, int *hour, int *min, int *sec);

    /* --- Файловая система (RamFS) --- */
    int    (*fs_exists)(const char *path);
    int    (*fs_is_dir)(const char *path);
    long   (*fs_size)(const char *path);
    long   (*fs_read)(const char *path, size_t off, void *buf, size_t len);
    int    (*fs_write)(const char *path, const void *data, size_t len);
    int    (*fs_touch)(const char *path);
    int    (*fs_mkdir)(const char *path);
    size_t (*fs_list)(const char *dir_path, pos_dirent_t *out, size_t max);
    void   (*fs_space)(uint32_t *free_bytes, uint32_t *total_bytes);

    /* --- Система --- */
    void        (*yield)(void);
    const char *(*os_version)(void);
    const char *(*arch_name)(void);
    const char *(*cpu_name)(void);
    const char *(*board_name)(void);

    /* --- Графика (может быть NULL в текстовом профиле) --- */
    int  (*gfx_available)(void);
    int  (*gfx_width)(void);
    int  (*gfx_height)(void);
    void (*gfx_clear)(uint8_t color);
    void (*gfx_put_pixel)(int x, int y, uint8_t color);
    void (*gfx_fill_rect)(int x, int y, int w, int h, uint8_t color);
    void (*gfx_draw_rect)(int x, int y, int w, int h, uint8_t color);
    void (*gfx_draw_string)(int x, int y, const char *s, uint8_t fg, uint8_t bg);
    void (*gfx_present)(void);

    /* --- Ввод указателя / клавиш (может быть NULL в текстовом профиле) --- */
    int  (*input_poll)(pos_input_event_t *ev);

    /* --- Расширение ФС (добавлено в 1.0+) --- */
    int  (*fs_rm)(const char *path);
    int  (*fs_rename)(const char *old_path, const char *new_path);

    /* --- Время (добавлено в 1.0+) --- */
    uint64_t (*uptime_s)(void);   /* секунд с запуска системы */

    /* --- Потоковая запись в RamFS (добавлено в 1.0+) ---
     * Нужна для установки больших файлов (пакеты, архивы) без буфера
     * размером со весь файл. Одновременно открыт один поток. */
    int  (*fs_stream_begin)(const char *path);
    int  (*fs_stream_write)(const void *data, size_t len);
    int  (*fs_stream_end)(void);
    void (*fs_stream_abort)(void);
} pos_api_t;

#ifdef POS_APP_STANDALONE
static const pos_api_t *g_pos_api = 0;
static inline const pos_api_t *pos_api_get(void) { return g_pos_api; }
#else
const pos_api_t *pos_api_get(void);
#endif

/* ---------------- Обёртки для прикладных программ ---------------- */

static inline uint32_t app_api_version(void) {
    const pos_api_t *api = pos_api_get();
    return api ? api->version : 0u;
}

/* Консоль */
static inline void app_print(const char *s) {
    const pos_api_t *api = pos_api_get();
    if (api && api->print && s) api->print(s);
}

static inline void app_putc(char c) {
    const pos_api_t *api = pos_api_get();
    if (api && api->putc) api->putc(c);
}

static inline int app_getc_nb(void) {
    const pos_api_t *api = pos_api_get();
    return (api && api->getc) ? api->getc() : -1;
}

static inline char app_getc(void) {
    const pos_api_t *api = pos_api_get();
    return (api && api->getc_blocking) ? api->getc_blocking() : 0;
}

static inline void app_clear(void) {
    const pos_api_t *api = pos_api_get();
    if (api && api->clear) api->clear();
}

static inline void app_goto(int row, int col) {
    const pos_api_t *api = pos_api_get();
    if (api && api->goto_xy) api->goto_xy(row, col);
}

static inline void app_set_color(uint8_t fg, uint8_t bg) {
    const pos_api_t *api = pos_api_get();
    if (api && api->set_color) api->set_color(fg, bg);
}

static inline void app_reset_color(void) {
    const pos_api_t *api = pos_api_get();
    if (api && api->reset_color) api->reset_color();
}

/* Память */
static inline void *app_alloc(size_t size) {
    const pos_api_t *api = pos_api_get();
    return (api && api->alloc) ? api->alloc(size) : (void *)0;
}

static inline void app_free(void *ptr) {
    const pos_api_t *api = pos_api_get();
    if (api && api->free) api->free(ptr);
}

static inline size_t app_mem_used(void) {
    const pos_api_t *api = pos_api_get();
    return (api && api->mem_used) ? api->mem_used() : 0u;
}

static inline size_t app_mem_total(void) {
    const pos_api_t *api = pos_api_get();
    return (api && api->mem_total) ? api->mem_total() : 0u;
}

/* Время */
static inline uint64_t app_time_ms(void) {
    const pos_api_t *api = pos_api_get();
    return (api && api->time_ms) ? api->time_ms() : 0u;
}

static inline uint64_t app_time_us(void) {
    const pos_api_t *api = pos_api_get();
    return (api && api->time_us) ? api->time_us() : 0u;
}

/* Аптайм: целые секунды с запуска системы (монотонно, не зависит от RTC).
 * Поле uptime_s добавлено в конец pos_api_t позже остальных, поэтому перед
 * его чтением проверяется размер таблицы: если ядро старее заголовка (или
 * таблица собрана без этого поля), используется app_time_ms() / 1000. */
static inline uint64_t app_uptime_s(void) {
    const pos_api_t *api = pos_api_get();
    if (!api) return 0u;
    if (api->size >= offsetof(pos_api_t, uptime_s) + sizeof(api->uptime_s) && api->uptime_s)
        return api->uptime_s();
    return app_time_ms() / 1000u;
}

static inline void app_sleep_ms(uint32_t ms) {
    const pos_api_t *api = pos_api_get();
    if (api && api->sleep_ms) api->sleep_ms(ms);
}

static inline void app_rtc(int *year, int *month, int *day, int *hour, int *min, int *sec) {
    const pos_api_t *api = pos_api_get();
    if (api && api->rtc) api->rtc(year, month, day, hour, min, sec);
}

/* Файловая система */
static inline int app_fs_exists(const char *path) {
    const pos_api_t *api = pos_api_get();
    return (api && api->fs_exists) ? api->fs_exists(path) : 0;
}

static inline int app_fs_is_dir(const char *path) {
    const pos_api_t *api = pos_api_get();
    return (api && api->fs_is_dir) ? api->fs_is_dir(path) : 0;
}

static inline long app_fs_size(const char *path) {
    const pos_api_t *api = pos_api_get();
    return (api && api->fs_size) ? api->fs_size(path) : -1;
}

static inline long app_fs_read(const char *path, size_t off, void *buf, size_t len) {
    const pos_api_t *api = pos_api_get();
    return (api && api->fs_read) ? api->fs_read(path, off, buf, len) : -1;
}

static inline int app_fs_write(const char *path, const void *data, size_t len) {
    const pos_api_t *api = pos_api_get();
    return (api && api->fs_write) ? api->fs_write(path, data, len) : -1;
}

static inline int app_fs_touch(const char *path) {
    const pos_api_t *api = pos_api_get();
    return (api && api->fs_touch) ? api->fs_touch(path) : -1;
}

static inline int app_fs_mkdir(const char *path) {
    const pos_api_t *api = pos_api_get();
    return (api && api->fs_mkdir) ? api->fs_mkdir(path) : -1;
}

static inline size_t app_fs_list(const char *dir_path, pos_dirent_t *out, size_t max) {
    const pos_api_t *api = pos_api_get();
    return (api && api->fs_list) ? api->fs_list(dir_path, out, max) : 0u;
}

static inline void app_fs_space(uint32_t *free_bytes, uint32_t *total_bytes) {
    const pos_api_t *api = pos_api_get();
    if (api && api->fs_space) api->fs_space(free_bytes, total_bytes);
}

static inline int app_fs_rm(const char *path) {
    const pos_api_t *api = pos_api_get();
    return (api && api->fs_rm) ? api->fs_rm(path) : -1;
}

static inline int app_fs_rename(const char *old_path, const char *new_path) {
    const pos_api_t *api = pos_api_get();
    return (api && api->fs_rename) ? api->fs_rename(old_path, new_path) : -1;
}

/* Потоковая запись файла: begin создаёт/усекает, write дописывает,
 * end фиксирует размер, abort удаляет недописанный файл. Поля добавлены
 * в конец pos_api_t, поэтому перед чтением проверяется размер таблицы. */
static inline int app_fs_stream_available(void) {
    const pos_api_t *api = pos_api_get();
    return api && api->size >= offsetof(pos_api_t, fs_stream_abort) +
                                  sizeof(api->fs_stream_abort) &&
           api->fs_stream_begin && api->fs_stream_write &&
           api->fs_stream_end && api->fs_stream_abort;
}

static inline int app_fs_stream_begin(const char *path) {
    const pos_api_t *api = pos_api_get();
    if (!api || api->size < offsetof(pos_api_t, fs_stream_begin) +
                           sizeof(api->fs_stream_begin) || !api->fs_stream_begin)
        return -1;
    return api->fs_stream_begin(path);
}

static inline int app_fs_stream_write(const void *data, size_t len) {
    const pos_api_t *api = pos_api_get();
    if (!api || api->size < offsetof(pos_api_t, fs_stream_write) +
                           sizeof(api->fs_stream_write) || !api->fs_stream_write)
        return -1;
    return api->fs_stream_write(data, len);
}

static inline int app_fs_stream_end(void) {
    const pos_api_t *api = pos_api_get();
    if (!api || api->size < offsetof(pos_api_t, fs_stream_end) +
                           sizeof(api->fs_stream_end) || !api->fs_stream_end)
        return -1;
    return api->fs_stream_end();
}

static inline void app_fs_stream_abort(void) {
    const pos_api_t *api = pos_api_get();
    if (!api || api->size < offsetof(pos_api_t, fs_stream_abort) +
                           sizeof(api->fs_stream_abort) || !api->fs_stream_abort)
        return;
    api->fs_stream_abort();
}

/* Система */
static inline void app_yield(void) {
    const pos_api_t *api = pos_api_get();
    if (api && api->yield) api->yield();
}

static inline const char *app_os_version(void) {
    const pos_api_t *api = pos_api_get();
    return (api && api->os_version) ? api->os_version() : "";
}

static inline const char *app_arch_name(void) {
    const pos_api_t *api = pos_api_get();
    return (api && api->arch_name) ? api->arch_name() : "";
}

static inline const char *app_cpu_name(void) {
    const pos_api_t *api = pos_api_get();
    return (api && api->cpu_name) ? api->cpu_name() : "";
}

static inline const char *app_board_name(void) {
    const pos_api_t *api = pos_api_get();
    return (api && api->board_name) ? api->board_name() : "";
}

/* Графика */
static inline int app_gfx_available(void) {
    const pos_api_t *api = pos_api_get();
    return (api && api->gfx_available) ? api->gfx_available() : 0;
}

static inline int app_gfx_width(void) {
    const pos_api_t *api = pos_api_get();
    return (api && api->gfx_width) ? api->gfx_width() : 0;
}

static inline int app_gfx_height(void) {
    const pos_api_t *api = pos_api_get();
    return (api && api->gfx_height) ? api->gfx_height() : 0;
}

static inline void app_gfx_clear(uint8_t color) {
    const pos_api_t *api = pos_api_get();
    if (api && api->gfx_clear) api->gfx_clear(color);
}

static inline void app_gfx_put_pixel(int x, int y, uint8_t color) {
    const pos_api_t *api = pos_api_get();
    if (api && api->gfx_put_pixel) api->gfx_put_pixel(x, y, color);
}

static inline void app_gfx_fill_rect(int x, int y, int w, int h, uint8_t color) {
    const pos_api_t *api = pos_api_get();
    if (api && api->gfx_fill_rect) api->gfx_fill_rect(x, y, w, h, color);
}

static inline void app_gfx_draw_rect(int x, int y, int w, int h, uint8_t color) {
    const pos_api_t *api = pos_api_get();
    if (api && api->gfx_draw_rect) api->gfx_draw_rect(x, y, w, h, color);
}

static inline void app_gfx_draw_string(int x, int y, const char *s, uint8_t fg, uint8_t bg) {
    const pos_api_t *api = pos_api_get();
    if (api && api->gfx_draw_string && s) api->gfx_draw_string(x, y, s, fg, bg);
}

static inline void app_gfx_present(void) {
    const pos_api_t *api = pos_api_get();
    if (api && api->gfx_present) api->gfx_present();
}

/* Ввод */
static inline int app_input_poll(pos_input_event_t *ev) {
    const pos_api_t *api = pos_api_get();
    return (api && api->input_poll && ev) ? api->input_poll(ev) : 0;
}

/* Точка входа для классических однофайловых программ. */
void app_main(void);

#ifdef POS_APP_STANDALONE
/* Точка входа для автономных (сторонних) бинарных модулей. */
#ifdef POS_APP_HAS_ARGS
int app_main_args(int argc, char **argv);
static inline int pos_app_entry(const pos_api_t *api, int argc, char **argv) {
    if (!api || api->size < sizeof(pos_api_t)) return -1;
    g_pos_api = api;
    return app_main_args(argc, argv);
}
#else
static inline int pos_app_entry(const pos_api_t *api, int argc, char **argv) {
    (void)argc; (void)argv;
    if (!api || api->size < sizeof(pos_api_t)) return -1;
    g_pos_api = api;
    app_main();
    return 0;
}
#endif
#endif

#endif /* PROSHIVKAOS_APP_API_H */
