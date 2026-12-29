/* gui/settings_app.h — приложение "Настройки" в стиле Windows 11.
 *
 * Слева навигация (страницы «Вид» и «Экран»), справа карточки: радиокнопки темы
 * и разрешения, переключатель обоев, цвета рабочего стола, сегментный
 * переключатель масштаба. Работает мышью; клавиши прежнего текстового меню
 * (L/D/N/M, W, 1-4, A/B/C/E/F, 5-7) остаются рабочими.
 *
 * Приложение само ничего не применяет: клик или клавиша возвращают код
 * SETTINGS_*, а wm.c меняет тему, разрешение и масштаб и затем передаёт новое
 * состояние через settings_app_set_state().
 */
#ifndef GUI_SETTINGS_APP_H
#define GUI_SETTINGS_APP_H

#include <stdint.h>
#include "window.h"

/* Результат обработки клика или клавиши: */
#define SETTINGS_NOTHING       0
#define SETTINGS_COLOR_CHANGED 1
#define SETTINGS_RES_320x200   2
#define SETTINGS_RES_640x480   3
#define SETTINGS_RES_800x600   4
#define SETTINGS_RES_1920x1080 13
#define SETTINGS_RES_1440x900  14
#define SETTINGS_WALLPAPER     5
#define SETTINGS_THEME_LIGHT      6
#define SETTINGS_THEME_DARK       7
#define SETTINGS_THEME_WIN11      8
#define SETTINGS_THEME_WIN11_DARK 9
#define SETTINGS_SCALE_1          10
#define SETTINGS_SCALE_2          11
#define SETTINGS_SCALE_3          12

#define SETTINGS_MAX_HITS 32

typedef struct { int x, y, w, h, code; } settings_hit_t;

typedef struct {
    const gui_window_t *win;
    uint8_t *desktop_bg;          /* указатель на цвет фона рабочего стола в wm.c */

    int page;                     /* 0 — «Вид», 1 — «Экран» */

    /* Текущее состояние системы (задаёт wm.c через settings_app_set_state). */
    int theme;                    /* GUI_THEME_* */
    int wallpaper;                /* 1 — обои, 0 — сплошной цвет */
    int res_w, res_h;
    int scale;                    /* 1..3 */
    int dark;                     /* тёмное оформление окна настроек */

    /* Кликабельные области, пересчитываются при каждой отрисовке. */
    settings_hit_t hit[SETTINGS_MAX_HITS];
    int nhits;
} settings_app_t;

void settings_app_init(settings_app_t *app, const gui_window_t *win, uint8_t *desktop_bg);
void settings_app_set_state(settings_app_t *app, int theme, int wallpaper,
                            int res_w, int res_h, int scale, int dark);
void settings_app_render(settings_app_t *app);
int  settings_app_handle_click(settings_app_t *app, int mx, int my);
int  settings_app_handle_char(settings_app_t *app, char c);

#endif
