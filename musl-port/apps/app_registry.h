/* apps/app_registry.h — реестр приложений и привязка бэкендов к app_api.h.
 *
 * Внутренний заголовок ядра/оболочек (shell.c, terminal_app.c). Сами
 * сторонние программы подключают только apps/app_api.h.
 */
#ifndef PROSHIVKAOS_APP_REGISTRY_H
#define PROSHIVKAOS_APP_REGISTRY_H

#include "app_api.h"

#define POS_APP_MAX_REGISTERED 32

typedef int (*pos_app_main_t)(int argc, char **argv);

typedef struct {
    const char    *name;
    const char    *desc;
    pos_app_main_t entry;
} pos_app_desc_t;

typedef struct {
    void (*print)(const char *s);
    void (*putc)(char c);
    int  (*getc)(void);
    char (*getc_blocking)(void);
    void (*clear)(void);
    void (*goto_xy)(int row, int col);
    void (*set_color)(uint8_t fg, uint8_t bg);
    void (*reset_color)(void);
} pos_console_ops_t;

typedef struct {
    int  (*gfx_available)(void);
    int  (*gfx_width)(void);
    int  (*gfx_height)(void);
    void (*gfx_clear)(uint8_t color);
    void (*gfx_put_pixel)(int x, int y, uint8_t color);
    void (*gfx_fill_rect)(int x, int y, int w, int h, uint8_t color);
    void (*gfx_draw_rect)(int x, int y, int w, int h, uint8_t color);
    void (*gfx_draw_string)(int x, int y, const char *s, uint8_t fg, uint8_t bg);
    void (*gfx_present)(void);
    int  (*input_poll)(pos_input_event_t *ev);
} pos_gfx_ops_t;

/* Регистрация и запуск приложений */
int  app_register(const char *name, const char *desc, pos_app_main_t entry);
size_t app_count(void);
const pos_app_desc_t *app_get(size_t index);
const pos_app_desc_t *app_find(const char *name);
int  app_run(const char *name, int argc, char **argv);

/* Идемпотентная регистрация встроенных примеров/программ (hello и т.п.). */
void apps_builtin_init(void);

/* Привязка консольного и графического бэкендов (для text / gui / touch). */
void app_runtime_set_console(const pos_console_ops_t *ops);
void app_runtime_get_console(pos_console_ops_t *out);
void app_runtime_set_gfx(const pos_gfx_ops_t *ops);

/* Инициализация бэкендов профиля (реализуются в app_runtime_console.c / app_runtime_gfx.c). */
void app_backend_console_init(void);
void app_backend_gfx_init(void);

#endif /* PROSHIVKAOS_APP_REGISTRY_H */
