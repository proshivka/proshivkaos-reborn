/* gui/wm.c — оконный менеджер proshivkaOS NEXT (стили Windows XP и Windows 11).
 * Рабочий стол при старте чист — окна открываются через меню "Пуск".
 * Мышь/тачпад: клик — фокус/меню, тяга за title bar — перенос окна,
 * тяга за правый нижний угол — ресайз. Tab переключает фокус клавиатурой
 * между окнами (а внутри терминала выполняет автодополнение).
 */
#include "hal_gfx.h"
#include "gfxfb.h"
#include "window.h"
#include "wallpaper.h"
#include "cursor.h"
#include "icon.h"
#include "terminal_app.h"
#include "settings_app.h"
#include "files_app.h"
#include "image_app.h"
#include "mouse.h"
#include "rtc.h"
#include "terminal_net.h"
#include "hal.h"
#include "ramfs.h"
#include "wm_tile.h"
#include "wm_conf.h"

int keyboard_poll(void);          /* arch/x86/keyboard.c */
int keyboard_get_layout(void);    /* arch/x86/keyboard.c */
int keyboard_get_mods(void);      /* arch/x86/keyboard.c: бит0 Alt, бит1 Shift */
int keyboard_translate_layout(int c);   /* arch/x86/keyboard.c: символ USB-клавиатуры -> текущая раскладка */
__attribute__((weak)) int usb_hid_kbd_poll(void) { return -1; }
__attribute__((weak)) int usb_hid_kbd_mods(void) { return 0; }
__attribute__((weak)) int usb_hid_mouse_poll(mouse_event_t *ev) { (void)ev; return 0; }

/* Окна — это слоты. Терминал и «Проводник» хранят всё состояние в своей структуре,
 * поэтому у них несколько экземпляров; у просмотрщика изображений состояние
 * глобальное (буферы декодера), у настроек оно одно, так что эти двое — в единственном
 * числе, повторный запуск просто возвращает им фокус. */
#define N_TERM  4
#define N_FILES 3
#define WIN_TERM0    0
#define WIN_FILES0   (WIN_TERM0 + N_TERM)
#define WIN_IMAGE    (WIN_FILES0 + N_FILES)
#define WIN_SETTINGS (WIN_IMAGE + 1)
#define WIN_COUNT    (WIN_SETTINGS + 1)
#define FOCUS_NONE   (-1)

enum { K_TERMINAL = 0, K_FILES, K_IMAGE, K_SETTINGS, K_COUNT };   /* порядок = пункты меню «Пуск» */

static int win_kind(int id) {
    if (id < WIN_FILES0) return K_TERMINAL;
    if (id < WIN_IMAGE)  return K_FILES;
    return id == WIN_IMAGE ? K_IMAGE : K_SETTINGS;
}

static gui_window_t wins[WIN_COUNT];
static int z_order[WIN_COUNT] = { 0, 1, 2, 3, 4, 5, 6, 7, 8 };

static const char *const win_titles[WIN_COUNT] = {
    "Терминал", "Терминал 2", "Терминал 3", "Терминал 4",
    "Проводник", "Проводник 2", "Проводник 3",
    "Изображения", "Настройки"
};

static int win_icon(int id) {
    switch (win_kind(id)) {
    case K_TERMINAL: return ICON_TERMINAL;
    case K_FILES:    return ICON_FOLDER;
    case K_IMAGE:    return ICON_PUBLIC;
    default:         return ICON_SETTINGS;
    }
}

static terminal_app_t terms[N_TERM];
static files_app_t    files_apps[N_FILES];
static settings_app_t settings;
static image_app_t    img_app;
static uint8_t th_fg, th_term_bg;       /* цвета текущей темы: нужны свежесозданным окнам */

static uint8_t desktop_bg = GFX_CYAN;
static int desktop_wallpaper = 1;
static int theme = GUI_THEME_XP_LIGHT;
static int ui_scale = 1;
static int screen_w = 320, screen_h = 200;
static int mouse_x, mouse_y;
static int start_menu_open = 0;
static int calendar_open = 0;
static int cal_year = 2026, cal_month = 1;
static int last_layout = 0;
static int need_render = 0;   /* «неизвестно что изменилось» — перерисовать весь экран */
static int focus = FOCUS_NONE;

/* ---- тайлинговый режим (docs/WM_TILING.md) ----
 * Включён по умолчанию. Плавающий режим (XP/Win11) возвращается сборкой с
 * -DPROSHIVKA_WM_FLOATING. */
#ifdef PROSHIVKA_WM_FLOATING
static int tiling_on = 0;
#else
static int tiling_on = 1;
#endif
#define WM_CONF_PATH "/etc/wm.conf"
#define WM_CONF_MAX  4096
static wmt_tree_t tree;
static wmc_conf_t conf;
static char conf_buf[WM_CONF_MAX];
static const char *const kind_names[K_COUNT] = { "terminal", "files", "image", "settings" };

_Static_assert(HAL_KEY_UP == WMC_KEY_UP && HAL_KEY_DOWN == WMC_KEY_DOWN &&
               HAL_KEY_LEFT == WMC_KEY_LEFT && HAL_KEY_RIGHT == WMC_KEY_RIGHT,
               "wm_conf.h: коды стрелок разошлись с hal.h");

static int is_dark_theme(void) {
    return theme == GUI_THEME_XP_DARK || theme == GUI_THEME_WIN11_DARK;
}

static void set_focus_win(int new_focus) {
    focus = new_focus;
    if (new_focus >= 0) wmt_focus_win(&tree, new_focus);
    for (int i = 0; i < WIN_COUNT; i++)
        wins[i].focused = (i == focus);

    if (new_focus >= 0 && new_focus < WIN_COUNT) {
        int pos = -1;
        for (int i = 0; i < WIN_COUNT; i++)
            if (z_order[i] == new_focus) { pos = i; break; }
        if (pos >= 0) {
            for (int i = pos; i < WIN_COUNT - 1; i++)
                z_order[i] = z_order[i + 1];
            z_order[WIN_COUNT - 1] = new_focus;
        }
    }
}

static void clamp_window(gui_window_t *win, int tb_h) {
    if (win->maximized) {
        win->x = 0; win->y = 0;
        win->w = screen_w; win->h = screen_h - tb_h;
    } else {
        if (win->w > screen_w) win->w = screen_w;
        if (win->h > screen_h - tb_h) win->h = screen_h - tb_h;
        if (win->x + win->w > screen_w) win->x = screen_w - win->w;
        if (win->x < 0) win->x = 0;
        if (win->y + win->h > screen_h - tb_h)
            win->y = screen_h - tb_h - win->h;
        if (win->y < 0) win->y = 0;
    }
}

/* Пересчитать плитки и перенести геометрию в gui_window_t. */
static void retile(void) {
    int tb_h = gui_taskbar_height(screen_h, theme);
    wmt_layout(&tree, 0, 0, screen_w, screen_h - tb_h, conf.gap * ui_scale);
    for (int i = 0; i < WIN_COUNT; i++) {
        int x, y, w, h;
        if (wins[i].open && wmt_rect(&tree, i, &x, &y, &w, &h)) {
            wins[i].x = x; wins[i].y = y; wins[i].w = w; wins[i].h = h;
            wins[i].maximized = 0;
            wins[i].minimized = 0;
        }
    }
}

/* Окно рисуется и принимает клики, только если оно открыто и не скрыто
 * (свёрнуто или перекрыто fullscreen-плиткой). */
static int win_visible(int id) {
    if (!wins[id].open || wins[id].minimized) return 0;
    if (tiling_on && !wmt_rect(&tree, id, 0, 0, 0, 0)) return 0;
    return 1;
}

static void layout_windows(void) {
    if (tiling_on) { retile(); return; }
    int tb_h = gui_taskbar_height(screen_h, theme);
    for (int i = 0; i < WIN_COUNT; i++)
        clamp_window(&wins[i], tb_h);
}

static void apply_theme(void) {
    int dark = is_dark_theme();
    gui_set_theme(theme);
    gui_theme_sync_palette(theme);

    uint8_t fg, term_bg, ui_bg;
    if (theme == GUI_THEME_WIN11_DARK) {
        fg = GFX_W11_DARK_TEXT; term_bg = GFX_W11_DARK_TERM; ui_bg = GFX_W11_DARK_BG;
    } else if (theme == GUI_THEME_WIN11_LIGHT) {
        fg = GFX_W11_LIGHT_TEXT; term_bg = GFX_W11_LIGHT_TERM; ui_bg = GFX_W11_LIGHT_BG;
    } else if (theme == GUI_THEME_XP_DARK) {
        fg = GFX_WHITE; term_bg = GFX_DARK_GREY; ui_bg = GFX_DARK_GREY;
    } else {
        fg = GFX_BLACK; term_bg = GFX_WHITE; ui_bg = GFX_LIGHT_GREY;
    }

    th_fg = fg;
    th_term_bg = term_bg;
    (void)ui_bg;
    for (int t = 0; t < N_TERM; t++)
        if (wins[WIN_TERM0 + t].open) gconsole_set_colors(&terms[t].console, fg, term_bg);
    for (int f = 0; f < N_FILES; f++)
        if (wins[WIN_FILES0 + f].open) files_app_set_theme(&files_apps[f], dark, ui_scale, fg, term_bg);
    image_app_set_theme(&img_app, dark, ui_scale);

    layout_windows();
}

static void apply_ui_scale(int new_scale) {
    if (new_scale < 1) new_scale = 1;
    if (new_scale > 3) new_scale = 3;
    ui_scale = new_scale;

    gui_set_scale(ui_scale);
    for (int t = 0; t < N_TERM; t++)
        if (wins[WIN_TERM0 + t].open) gconsole_set_scale(&terms[t].console, ui_scale);
    apply_theme();

    static const int base_w[K_COUNT] = { 150, 160, 170, 140 };
    static const int base_h[K_COUNT] = { 150, 150, 150, 150 };
    int tb_h = gui_taskbar_height(screen_h, theme);
    int max_h = screen_h - tb_h;
    if (max_h < MIN_WIN_H) max_h = MIN_WIN_H;

    for (int i = 0; i < WIN_COUNT; i++) {
        if (!wins[i].maximized) {
            int w = base_w[win_kind(i)] * ui_scale;
            int h = base_h[win_kind(i)] * ui_scale;
            if (w > screen_w) w = screen_w;
            if (h > max_h) h = max_h;
            wins[i].w = w;
            wins[i].h = h;
        }
    }

    layout_windows();
}

static void toggle_maximize(gui_window_t *win) {
    int tb_h = gui_taskbar_height(screen_h, theme);
    if (win->maximized) {
        win->x = win->saved_x; win->y = win->saved_y;
        win->w = win->saved_w; win->h = win->saved_h;
        win->maximized = 0;
    } else {
        win->saved_x = win->x; win->saved_y = win->y;
        win->saved_w = win->w; win->saved_h = win->h;
        win->x = 0; win->y = 0;
        win->w = screen_w; win->h = screen_h - tb_h;
        win->maximized = 1;
    }
}

/* Содержимое окна. Консоль помнит, что нарисовано (тень клеток), и дорисовывает
 * только отличия; invalidate_first нужен, когда под ней перерисовали фон.
 * invalidate_after — когда рисовали под частичным отсечением: тогда экран
 * не соответствует тени целиком, и доверять ей нельзя. */
static int console_touched[N_TERM];   /* консоль терминала рисовалась в этом кадре */

static void draw_window_content(int id, int invalidate_first, int invalidate_after) {
    switch (win_kind(id)) {
    case K_TERMINAL: {
        int t = id - WIN_TERM0;
        gconsole_t *gc = &terms[t].console;
        if (invalidate_first) gconsole_invalidate(gc);
        gconsole_render(gc);
        if (invalidate_after) gconsole_invalidate(gc);
        console_touched[t] = 1;     /* доверять ли тени после кадра, решает render_frame */
        break;
    }
    case K_FILES:
        files_app_render(&files_apps[id - WIN_FILES0]);
        break;
    case K_IMAGE:
        image_app_render(&img_app);
        break;
    default:
        settings_app_set_state(&settings, theme, desktop_wallpaper, screen_w, screen_h,
                               ui_scale, is_dark_theme());
        settings_app_render(&settings);
        break;
    }
}

static void draw_window_by_id(int id, int dark, int partial) {
    const gui_window_t *win = &wins[id];
    if (!win_visible(id)) return;
    gui_draw_window_chrome(win, dark);
    (void)partial;
    draw_window_content(id, 1, 0);
}

#define CURSOR_SAVE_MAX_W 36
#define CURSOR_SAVE_MAX_H 48

static uint32_t cursor_save_buf[CURSOR_SAVE_MAX_W * CURSOR_SAVE_MAX_H];
static int cursor_saved = 0;
static int cursor_save_x0 = 0, cursor_save_y0 = 0;
static int cursor_save_w = 0, cursor_save_h = 0;
static int cursor_save_sw = 0, cursor_save_sh = 0;   /* размер экрана на момент сохранения */

static void save_cursor_bg(int mx, int my, int scale) {
    if (scale < 1) scale = 1;
    int x0 = mx - scale;
    int y0 = my - scale;
    int x1 = mx + 10 * scale;
    int y1 = my + 14 * scale;

    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > screen_w) x1 = screen_w;
    if (y1 > screen_h) y1 = screen_h;

    int w = x1 - x0;
    int h = y1 - y0;
    if (w <= 0 || h <= 0 || w > CURSOR_SAVE_MAX_W || h > CURSOR_SAVE_MAX_H) {
        cursor_saved = 0;
        return;
    }

    const uint32_t *back = gfxfb_backbuffer32();
    for (int y = 0; y < h; y++) {
        const uint32_t *src = &back[(long)(y0 + y) * screen_w + x0];
        uint32_t *dst = &cursor_save_buf[y * w];
        for (int x = 0; x < w; x++)
            dst[x] = src[x];
    }
    cursor_save_x0 = x0;
    cursor_save_y0 = y0;
    cursor_save_w = w;
    cursor_save_h = h;
    cursor_save_sw = screen_w;
    cursor_save_sh = screen_h;
    cursor_saved = 1;
}

static void restore_cursor_bg(void) {
    if (!cursor_saved) return;
    if (cursor_save_sw != screen_w || cursor_save_sh != screen_h) {   /* сменилось разрешение */
        cursor_saved = 0;
        return;
    }
    uint32_t *back = gfxfb_backbuffer32();
    for (int y = 0; y < cursor_save_h; y++) {
        const uint32_t *src = &cursor_save_buf[y * cursor_save_w];
        uint32_t *dst = &back[(long)(cursor_save_y0 + y) * screen_w + cursor_save_x0];
        for (int x = 0; x < cursor_save_w; x++)
            dst[x] = src[x];
    }
    gfxfb_mark_dirty(cursor_save_x0, cursor_save_y0, cursor_save_w, cursor_save_h);
    cursor_saved = 0;
}

/* ---------------- учёт повреждений ----------------
 *
 * Раньше любой повод перерисовать (нажатая клавиша, шаг перетаскивания) означал
 * кадр целиком: обои на весь экран, все окна, панель — и столько же пикселей
 * в видеопамять. Теперь кадр считается по разнице с прошлым нарисованным
 * состоянием, и перерисовывается только изменившееся:
 *   - окно сдвинулось / сменило размер, фокус, видимость, подсветку кнопок →
 *     его старый и новый прямоугольник (с запасом на тень);
 *   - панель задач, часы, раскладка → полоса панели;
 *   - тема, масштаб, разрешение, обои, меню «Пуск», календарь → весь экран;
 *   - изменилось содержимое окна (ввод в терминал) → прямоугольник этого окна.
 * Каждый прямоугольник рисуется всей сценой снизу вверх под отсечением, так что
 * результат совпадает с полной перерисовкой пиксель в пиксель — это проверяет
 * tools/wm_render_test.c. Вернуть полную перерисовку при каждом кадре можно
 * сборкой с -DPROSHIVKA_WM_FULL_REDRAW. */

#ifdef PROSHIVKA_WM_FULL_REDRAW
#define DAMAGE_ENABLED 0
#else
#define DAMAGE_ENABLED 1
#endif

typedef struct { int x0, y0, x1, y1; } wrect_t;
#define DMG_MAX 6

static wrect_t dmg[DMG_MAX];
static int ndmg = 0;
static int dmg_all = 1;                  /* перерисовать весь экран */
static int want_frame = 0;               /* что-то могло измениться — сверить с прошлым кадром */
static int content_dirty[WIN_COUNT];     /* изменилось содержимое окна */
static int term_prev_valid[N_TERM];      /* тень консоли терминала описывала экран до кадра */
static int term_band_on[N_TERM];         /* ...и в этом кадре перерисовывается только полоса */
static wrect_t term_band[N_TERM];

typedef struct { int vis, x, y, w, h, focused, maximized, zpos, hover; } wsig_t;
typedef struct { int theme, scale, sw, sh, wallpaper, bg, start_open, cal_open, cal_y, cal_m; } gsig_t;
typedef struct { int open_mask, min_mask, focus, layout, clk_h, clk_mi, hover_start, hover_btn; } tsig_t;
static wsig_t cur_w[WIN_COUNT], last_w[WIN_COUNT];
static gsig_t cur_g, last_g;
static tsig_t cur_t, last_t;
static int sig_valid = 0;

/* Время для панели. Читается из RTC раз в секунду в gui_step(), а не в каждом
 * кадре: обращение к CMOS — это порты ввода-вывода. */
static int clk_y = 2026, clk_mo = 1, clk_d = 1, clk_h = 0, clk_mi = 0, clk_valid = 0;

static int rects_touch(const wrect_t *a, const wrect_t *b) {
    return a->x0 <= b->x1 && b->x0 <= a->x1 && a->y0 <= b->y1 && b->y0 <= a->y1;
}

static int rect_hits(const wrect_t *a, int x, int y, int w, int h) {
    return a->x0 < x + w && x < a->x1 && a->y0 < y + h && y < a->y1;
}

static void damage_rect(int x0, int y0, int x1, int y1) {
    if (dmg_all) return;
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 > screen_w) x1 = screen_w;
    if (y1 > screen_h) y1 = screen_h;
    if (x0 >= x1 || y0 >= y1) return;

    wrect_t r = { x0, y0, x1, y1 };
    int merged = 1;
    while (merged) {                     /* сливаем всё, что касается нового */
        merged = 0;
        for (int i = 0; i < ndmg; i++) {
            if (!rects_touch(&dmg[i], &r)) continue;
            if (dmg[i].x0 < r.x0) r.x0 = dmg[i].x0;
            if (dmg[i].y0 < r.y0) r.y0 = dmg[i].y0;
            if (dmg[i].x1 > r.x1) r.x1 = dmg[i].x1;
            if (dmg[i].y1 > r.y1) r.y1 = dmg[i].y1;
            dmg[i] = dmg[--ndmg];
            merged = 1;
            break;
        }
    }
    if (ndmg == DMG_MAX) {               /* мест нет — всё в один охватывающий */
        for (int i = 0; i < ndmg; i++) {
            if (dmg[i].x0 < r.x0) r.x0 = dmg[i].x0;
            if (dmg[i].y0 < r.y0) r.y0 = dmg[i].y0;
            if (dmg[i].x1 > r.x1) r.x1 = dmg[i].x1;
            if (dmg[i].y1 > r.y1) r.y1 = dmg[i].y1;
        }
        ndmg = 0;
    }
    dmg[ndmg++] = r;
    /* Три четверти экрана и больше — проще нарисовать всё. */
    if ((long)(r.x1 - r.x0) * (r.y1 - r.y0) * 4 >= (long)screen_w * screen_h * 3)
        dmg_all = 1;
}

/* Окно вместе с тенью и обводкой: на сколько пикселей рисуется за его границы. */
static int shadow_reach(void) {
    return 12 + 4 * ui_scale;                       /* для повреждений — с запасом */
}
/* Всё, что окно может закрасить: сама рамка плюс тень, а у очень узкого или низкого окна —
 * ещё и заголовок: кнопки уезжают влево за границу, а текст заголовка не обрезается по ширине
 * окна и уходит вправо на соседей. */
static void window_extent(int id, int x, int y, int w, int h, int *x0, int *y0, int *x1, int *y1) {
    int m = shadow_reach();
    int minw = 64 * ui_scale, minh = 24 * ui_scale;
    int ex = w < minw ? minw - w : 0;
    int ey = h < minh ? minh - h : 0;
    int title_right = 24 * ui_scale + hal_gfx_string_width(wins[id].title, ui_scale) - w;
    if (title_right < 0) title_right = 0;
    *x0 = x - m - ex;
    *y0 = y - m - ey;
    *x1 = x + w + m + title_right;
    *y1 = y + h + m + ey;
}

static void damage_window_rect(int id, int x, int y, int w, int h) {
    int x0, y0, x1, y1;
    window_extent(id, x, y, w, h, &x0, &y0, &x1, &y1);
    damage_rect(x0, y0, x1, y1);
}

static int win_hover_bits(int id) {
    const gui_window_t *w = &wins[id];
    return (gui_point_in_close_button(mouse_x, mouse_y, w) ? 1 : 0) |
           (gui_point_in_maximize_button(mouse_x, mouse_y, w) ? 2 : 0) |
           (gui_point_in_minimize_button(mouse_x, mouse_y, w) ? 4 : 0);
}

/* Снимок того, от чего зависит картинка. Подсветка под курсором тоже входит:
 * заголовок и панель при перерисовке смотрят на положение мыши. */
static void compute_signatures(void) {
    if (!clk_valid) {
        int s;
        rtc_read(&clk_y, &clk_mo, &clk_d, &clk_h, &clk_mi, &s);
        clk_valid = 1;
    }

    cur_g = (gsig_t){ theme, ui_scale, screen_w, screen_h, desktop_wallpaper, desktop_bg,
                      start_menu_open, calendar_open, cal_year, cal_month };

    for (int id = 0; id < WIN_COUNT; id++) {
        wsig_t sg = { 0 };
        if (win_visible(id)) {
            sg.vis = 1;
            sg.x = wins[id].x; sg.y = wins[id].y; sg.w = wins[id].w; sg.h = wins[id].h;
            sg.focused = wins[id].focused;
            sg.maximized = wins[id].maximized;
            for (int z = 0; z < WIN_COUNT; z++)
                if (z_order[z] == id) sg.zpos = z;
            sg.hover = win_hover_bits(id);
        }
        cur_w[id] = sg;
    }

    int tb_count = 0, open_mask = 0, min_mask = 0;
    for (int i = 0; i < WIN_COUNT; i++) {
        if (wins[i].open) { tb_count++; open_mask |= 1 << i; }
        if (wins[i].minimized) min_mask |= 1 << i;
    }
    int sx, sy, sw, sh;
    gui_start_button_rect(screen_w, screen_h, tb_count, &sx, &sy, &sw, &sh);
    int hover_btn = -1, idx = 0;
    for (int i = 0; i < WIN_COUNT; i++) {
        if (!wins[i].open) continue;
        int bx, by, bw, bh;
        gui_taskbar_button_rect(screen_w, screen_h, idx++, tb_count, &bx, &by, &bw, &bh);
        if (gui_point_in_rect(mouse_x, mouse_y, bx, by, bw, bh)) hover_btn = i;
    }
    cur_t = (tsig_t){ open_mask, min_mask, focus, keyboard_get_layout(), clk_h, clk_mi,
                      gui_point_in_rect(mouse_x, mouse_y, sx, sy, sw, sh), hover_btn };
}

static void content_rect_of(int id, int *x, int *y, int *w, int *h) {
    gui_window_content_rect(&wins[id], x, y, w, h);
}

/* Сверить состояние с прошлым кадром и набрать прямоугольники перерисовки. */
static void collect_damage(void) {
    compute_signatures();
    ndmg = 0;
    dmg_all = 0;
    for (int t = 0; t < N_TERM; t++) {
        /* годна ли тень консоли: нет — если терминал скрыт (под ним могли рисовать) */
        int tmp;
        console_touched[t] = 0;
        term_band_on[t] = 0;
        if (!win_visible(WIN_TERM0 + t)) gconsole_set_valid(&terms[t].console, 0);
        term_prev_valid[t] = win_visible(WIN_TERM0 + t) &&
                             gconsole_dirty_span(&terms[t].console, &tmp, &tmp) != 0;
    }

    if (!DAMAGE_ENABLED || !sig_valid || need_render ||
        __builtin_memcmp(&cur_g, &last_g, sizeof cur_g) != 0)
        dmg_all = 1;
    need_render = 0;

    if (!dmg_all) {
        for (int id = 0; id < WIN_COUNT; id++) {
            if (__builtin_memcmp(&cur_w[id], &last_w[id], sizeof(wsig_t)) == 0) continue;
            if (last_w[id].vis) damage_window_rect(id, last_w[id].x, last_w[id].y, last_w[id].w, last_w[id].h);
            if (cur_w[id].vis)  damage_window_rect(id, cur_w[id].x, cur_w[id].y, cur_w[id].w, cur_w[id].h);
        }
        if (__builtin_memcmp(&cur_t, &last_t, sizeof cur_t) != 0) {
            int tb_h = gui_taskbar_height(screen_h, theme);
            damage_rect(0, screen_h - tb_h - 4 * ui_scale, screen_w, screen_h);
        }
    }

    /* Изменилось содержимое окна. Перерисовывается окно целиком под отсечением
     * (рамка и содержимое) — точечно дорисовывать нельзя: сглаженные глифы выходят
     * за свою клетку, и результат отличался бы от полной перерисовки. Для консоли
     * терминала отсечение сужается до полосы от первой изменившейся строки: ввод
     * в нижней строке трогает одну-две строки, а не весь развёрнутый экран. */
    for (int id = 0; id < WIN_COUNT; id++) {
        int cand = content_dirty[id] && win_visible(id);
        content_dirty[id] = 0;
        if (!cand || dmg_all) continue;

        int top = 0, bottom = -1;
        int tix = id - WIN_TERM0;
        int r = (win_kind(id) == K_TERMINAL) ? gconsole_dirty_span(&terms[tix].console, &top, &bottom) : 0;
        if (r < 0) continue;                       /* на экране уже всё как надо */
        if (r == 0) {
            damage_window_rect(id, wins[id].x, wins[id].y, wins[id].w, wins[id].h);
        } else {
            int ex0, ey0, ex1, ey1;
            window_extent(id, wins[id].x, wins[id].y, wins[id].w, wins[id].h, &ex0, &ey0, &ex1, &ey1);
            int y1 = (bottom < 0) ? ey1 : bottom;
            term_band[tix] = (wrect_t){ ex0, top, ex1, y1 };
            term_band_on[tix] = 1;
            damage_rect(term_band[tix].x0, term_band[tix].y0, term_band[tix].x1, term_band[tix].y1);
        }
    }
}

static void commit_signatures(void) {
    last_g = cur_g;
    last_t = cur_t;
    for (int id = 0; id < WIN_COUNT; id++) last_w[id] = cur_w[id];
    sig_valid = 1;
}

/* Панель задач, меню «Пуск» и календарь — поверх окон. */
static void draw_shell_layer(int dark, const wrect_t *clip) {
    int tb_h = gui_taskbar_height(screen_h, theme);
    int tb_count = 0;
    for (int i = 0; i < WIN_COUNT; i++)
        if (wins[i].open) tb_count++;

    if (!clip || clip->y1 > screen_h - tb_h - 4 * ui_scale) {
        gui_draw_taskbar(screen_w, screen_h, tb_count, start_menu_open, clk_h, clk_mi, keyboard_get_layout());

        int tb_index = 0;
        for (int i = 0; i < WIN_COUNT; i++) {
            if (wins[i].open) {
                gui_draw_taskbar_button(screen_w, screen_h, tb_index++, tb_count,
                                        wins[i].title, win_icon(i),
                                        focus == i && !wins[i].minimized, dark);
            }
        }
    }

    if (start_menu_open)
        gui_draw_start_menu(screen_w, screen_h, dark);

    if (calendar_open)
        gui_draw_calendar(screen_w, screen_h, cal_year, cal_month, clk_y, clk_mo, clk_d, dark);
}

/* Вся сцена снизу вверх; под отсечением — внутри clip. */
static void draw_scene(const wrect_t *clip, int dark) {
    int partial = (clip != 0);

    if (desktop_wallpaper)
        gui_draw_wallpaper_themed(screen_w, screen_h, theme);
    else
        gui_draw_desktop(desktop_bg);

    for (int i = 0; i < WIN_COUNT; i++) {
        int id = z_order[i];
        if (!win_visible(id)) continue;
        if (clip) {
            int x0, y0, x1, y1;
            window_extent(id, wins[id].x, wins[id].y, wins[id].w, wins[id].h, &x0, &y0, &x1, &y1);
            if (!rect_hits(clip, x0, y0, x1 - x0, y1 - y0)) continue;
        }
        draw_window_by_id(id, dark, partial);
    }

    draw_shell_layer(dark, clip);
}

static void cursor_only_update(void) {
    gui_set_cursor_pos(mouse_x, mouse_y);
    if (cursor_saved)
        restore_cursor_bg();
    save_cursor_bg(mouse_x, mouse_y, ui_scale);
    gui_draw_cursor_scaled(mouse_x, mouse_y, ui_scale);
    if (cursor_saved)
        gfxfb_mark_dirty(cursor_save_x0, cursor_save_y0, cursor_save_w, cursor_save_h);
    hal_gfx_present();
}

static void render_frame(void) {
    int dark = is_dark_theme();
    gui_set_cursor_pos(mouse_x, mouse_y);

    collect_damage();

    if (!dmg_all && ndmg == 0) {
        cursor_only_update();            /* картинка не изменилась; курсор мог сдвинуться */
        return;
    }

    restore_cursor_bg();                 /* вернуть под курсором настоящие пиксели */

    if (dmg_all) {
        gfxfb_reset_base_clip();
        draw_scene(0, dark);
    } else {
        for (int k = 0; k < ndmg; k++) {
            gfxfb_set_base_clip(dmg[k].x0, dmg[k].y0, dmg[k].x1 - dmg[k].x0, dmg[k].y1 - dmg[k].y0);
            draw_scene(&dmg[k], dark);
        }
        gfxfb_reset_base_clip();
    }

    for (int t = 0; t < N_TERM; t++) {
        if (!console_touched[t]) continue;
        /* Тень консоли можно оставить, если экран под ней точно соответствует состоянию:
         * нарисована вся область содержимого, либо тень была годной и перерисована
         * вся изменившаяся полоса. Иначе — недоверие, следующий кадр нарисует полностью. */
        int cx, cy, cw, ch;
        content_rect_of(WIN_TERM0 + t, &cx, &cy, &cw, &ch);
        int full = dmg_all, band = 0;
        for (int k = 0; !full && k < ndmg; k++)
            if (dmg[k].x0 <= cx && dmg[k].y0 <= cy && dmg[k].x1 >= cx + cw && dmg[k].y1 >= cy + ch) full = 1;
        for (int k = 0; term_band_on[t] && !band && k < ndmg; k++)
            if (dmg[k].x0 <= term_band[t].x0 && dmg[k].y0 <= term_band[t].y0 &&
                dmg[k].x1 >= term_band[t].x1 && dmg[k].y1 >= term_band[t].y1) band = 1;
        int ok = full || (term_prev_valid[t] && (!term_band_on[t] || band));
        gconsole_set_valid(&terms[t].console, ok);
    }

    commit_signatures();

    save_cursor_bg(mouse_x, mouse_y, ui_scale);
    gui_draw_cursor_scaled(mouse_x, mouse_y, ui_scale);

    hal_gfx_present();
}

static int auto_ui_scale(int w, int h) {
    int min_dim = (w < h) ? w : h;
    if (min_dim >= 1000) return 3;
    if (min_dim >= 480)  return 2;
    return 1;
}

static void apply_resolution(int w, int h) {
    if (!hal_gfx_set_resolution(w, h))
        return;

    screen_w = hal_gfx_width();
    screen_h = hal_gfx_height();
    mouse_x = screen_w / 2;
    mouse_y = screen_h / 2;
    apply_ui_scale(auto_ui_scale(screen_w, screen_h));

    render_frame();
}

static int find_fallback_focus(int exclude);
static void open_image_from_files(const char *path);
#define open_image_from_files_cb open_image_from_files

/* Дерево тайлинга ведётся всегда, и в плавающем режиме тоже: переключаясь обратно в
 * тайлинг, окна возвращаются на свои места. Геометрию из него берёт только тайлинг. */
static void retile_if_tiling(void) {
    if (tiling_on) retile();
}

/* Свежий экземпляр приложения в слоте: терминал и «Проводник» запускаются с чистого листа. */
static void init_instance(int id) {
    switch (win_kind(id)) {
    case K_TERMINAL: {
        terminal_app_t *a = &terms[id - WIN_TERM0];
        terminal_app_init_colors(a, &wins[id], th_fg, th_term_bg);
        gconsole_set_scale(&a->console, ui_scale);
        break;
    }
    case K_FILES: {
        files_app_t *f = &files_apps[id - WIN_FILES0];
        files_app_init(f, &wins[id], open_image_from_files_cb);
        files_app_set_theme(f, is_dark_theme(), ui_scale, th_fg, th_term_bg);
        break;
    }
    default:
        break;
    }
}

static void open_window(int id) {
    int was_open = wins[id].open;
    wins[id].open = 1;
    wins[id].minimized = 0;
    if (!wmt_has(&tree, id)) {
        if (wmt_open(&tree, id) != 0) { wins[id].open = 0; return; }   /* пул дерева исчерпан */
        retile_if_tiling();
    }
    if (!was_open) init_instance(id);
    set_focus_win(id);
}

static void close_window(int id) {
    wins[id].open = 0;
    wins[id].minimized = 0;
    wmt_close(&tree, id);
    if (tiling_on) {
        retile();
        set_focus_win(wmt_focused_win(&tree));   /* -1 == FOCUS_NONE */
    } else if (focus == id) {
        set_focus_win(find_fallback_focus(id));
    } else {
        set_focus_win(focus);
    }
}

static void open_image_from_files(const char *path) {
    open_window(WIN_IMAGE);
    image_app_open(&img_app, path);
}

/* ---- конфиг и привязки клавиш ---- */

static int kind_by_name(const char *name) {
    for (int k = 0; k < K_COUNT; k++) {
        const char *a = kind_names[k], *b = name;
        while (*a && *a == *b) { a++; b++; }
        if (!*a && !*b) return k;
    }
    return -1;
}

/* Запуск приложения: терминал и «Проводник» — в первом свободном слоте (нового окна
 * нет, если все заняты — тогда просто фокус на последнем), остальные — единственное окно. */
static void spawn_kind(int kind) {
    int first = 0, n = 0;
    switch (kind) {
    case K_TERMINAL: first = WIN_TERM0;  n = N_TERM;  break;
    case K_FILES:    first = WIN_FILES0; n = N_FILES; break;
    case K_IMAGE:    open_window(WIN_IMAGE);    return;
    case K_SETTINGS: open_window(WIN_SETTINGS); return;
    default: return;
    }
    for (int i = 0; i < n; i++)
        if (!wins[first + i].open) { open_window(first + i); return; }
    set_focus_win(first + n - 1);
}

/* Умолчания, поверх них — /etc/wm.conf (если он есть). Ошибочные строки файла
 * пропускаются, остальные применяются. */
static void load_conf(void) {
    wmc_defaults(&conf);
    long n = ramfs_read(WM_CONF_PATH, 0, conf_buf, WM_CONF_MAX - 1);
    if (n > 0) wmc_parse(&conf, conf_buf, (size_t)n, 0);
}

static int dragging = 0, resizing = 0;
static gui_window_t *drag_target = 0;
static gui_window_t *resize_target = 0;

/* Плавающий режим <-> тайлинг на лету. Окна сохраняют текущую геометрию, дерево плиток
 * ведётся всё время, поэтому возврат в тайлинг восстанавливает прежнюю раскладку. */
static void set_tiling_mode(int on) {
    if (on == tiling_on) return;
    tiling_on = on;
    if (on) {
        for (int i = 0; i < WIN_COUNT; i++) {
            wins[i].maximized = 0;
            wins[i].minimized = 0;
        }
        retile();
    }
    dragging = resizing = 0;
    drag_target = resize_target = 0;
    need_render = 1;                     /* вид окон меняется целиком */
}

static void run_bind(const wmc_bind_t *b) {
    if (!tiling_on && (b->cmd == WMC_CMD_FOCUS || b->cmd == WMC_CMD_MOVE || b->cmd == WMC_CMD_SPLIT ||
                       b->cmd == WMC_CMD_RESIZE || b->cmd == WMC_CMD_FULLSCREEN))
        return;                          /* направления и размеры есть только у плиток */
    switch (b->cmd) {
    case WMC_CMD_EXEC: {
        int k = kind_by_name(b->str);
        if (k >= 0) spawn_kind(k);
        break;
    }
    case WMC_CMD_FLOAT:
        set_tiling_mode(!tiling_on);
        break;
    case WMC_CMD_MENU:
        start_menu_open = !start_menu_open;
        calendar_open = 0;
        break;
    case WMC_CMD_FOCUS:
        if (wmt_focus_dir(&tree, (wmt_dir_t)b->arg) == 0) set_focus_win(wmt_focused_win(&tree));
        break;
    case WMC_CMD_MOVE:
        if (wmt_move_dir(&tree, (wmt_dir_t)b->arg) == 0) retile();
        break;
    case WMC_CMD_SPLIT:
        wmt_split(&tree, b->arg);
        break;
    case WMC_CMD_RESIZE:
        if (wmt_resize(&tree, (wmt_dir_t)b->arg, b->arg2) == 0) retile();
        break;
    case WMC_CMD_KILL:
        if (focus >= 0) close_window(focus);
        break;
    case WMC_CMD_FULLSCREEN:
        wmt_toggle_fullscreen(&tree);
        retile();
        break;
    case WMC_CMD_RELOAD:
        load_conf();
        retile();
        break;
    default:
        break;
    }
    want_frame = 1;                      /* геометрию и фокус сверит учёт повреждений */
}

static unsigned long last_clock_sec = 0;
static int last_clock_min = -1;

static void gui_request_redraw(void) {
    for (int t = 0; t < N_TERM; t++)     /* сетевой вывод идёт в терминал, который выполняет команду */
        content_dirty[WIN_TERM0 + t] = 1;
    want_frame = 1;
}

static int find_fallback_focus(int exclude) {
    for (int i = WIN_COUNT - 1; i >= 0; i--) {
        int id = z_order[i];
        if (id != exclude && wins[id].open && !wins[id].minimized)
            return id;
    }
    return FOCUS_NONE;
}

/* Применить то, что вернуло приложение «Настройки» (клавиша или клик). */
static void apply_settings_result(int r) {
    if (r == SETTINGS_RES_320x200) apply_resolution(320, 200);
    else if (r == SETTINGS_RES_640x480) apply_resolution(640, 480);
    else if (r == SETTINGS_RES_800x600) apply_resolution(800, 600);
    else if (r == SETTINGS_RES_1440x900) apply_resolution(1440, 900);
    else if (r == SETTINGS_RES_1920x1080) apply_resolution(1920, 1080);
    else if (r == SETTINGS_WALLPAPER) desktop_wallpaper = 1;
    else if (r == SETTINGS_COLOR_CHANGED) desktop_wallpaper = 0;
    else if (r == SETTINGS_THEME_LIGHT)      { theme = GUI_THEME_XP_LIGHT;    apply_theme(); }
    else if (r == SETTINGS_THEME_DARK)       { theme = GUI_THEME_XP_DARK;     apply_theme(); }
    else if (r == SETTINGS_THEME_WIN11)      { theme = GUI_THEME_WIN11_LIGHT; desktop_wallpaper = 1; apply_theme(); }
    else if (r == SETTINGS_THEME_WIN11_DARK) { theme = GUI_THEME_WIN11_DARK;  desktop_wallpaper = 1; apply_theme(); }
    else if (r == SETTINGS_SCALE_1)          { apply_ui_scale(1); }
    else if (r == SETTINGS_SCALE_2)          { apply_ui_scale(2); }
    else if (r == SETTINGS_SCALE_3)          { apply_ui_scale(3); }
}

/* 1 только на кадр, где кнопка мыши была нажата (а не удерживается): переключатели
 * в «Настройках» не должны срабатывать повторно от дрожания мыши. */
static int click_edge = 0;

static int handle_window_click(int id) {
    gui_window_t *win = &wins[id];
    if (!win_visible(id)) return 0;

    if (gui_point_in_close_button(mouse_x, mouse_y, win)) {
        close_window(id);
        return 1;
    }
    if (gui_point_in_maximize_button(mouse_x, mouse_y, win)) {
        if (tiling_on) {                 /* в тайлинге кнопка — fullscreen плитки */
            set_focus_win(id);
            wmt_toggle_fullscreen(&tree);
            retile();
            return 1;
        }
        toggle_maximize(win);
        set_focus_win(id);
        return 1;
    }
    if (gui_point_in_minimize_button(mouse_x, mouse_y, win)) {
        if (tiling_on) { set_focus_win(id); return 1; }   /* сворачивать в тайлинге нечего */
        win->minimized = 1;
        if (focus == id) set_focus_win(find_fallback_focus(id));
        return 1;
    }
    if (!tiling_on && !win->maximized && gui_point_in_resize_grip(mouse_x, mouse_y, win)) {
        resizing = 1;
        resize_target = win;
        set_focus_win(id);
        return 1;
    }
    if (!tiling_on && !win->maximized && gui_point_in_titlebar(mouse_x, mouse_y, win)) {
        dragging = 1;
        drag_target = win;
        set_focus_win(id);
        return 1;
    }
    if (gui_point_in_rect(mouse_x, mouse_y, win->x, win->y, win->w, win->h)) {
        set_focus_win(id);
        content_dirty[id] = 1;
        if (win_kind(id) == K_FILES) files_app_handle_click(&files_apps[id - WIN_FILES0], mouse_x, mouse_y);
        else if (id == WIN_IMAGE) image_app_handle_click(&img_app, mouse_x, mouse_y);
        else if (id == WIN_SETTINGS && click_edge)
            apply_settings_result(settings_app_handle_click(&settings, mouse_x, mouse_y));
        return 1;
    }
    return 0;
}

static void gui_step(void) {
    rtc_uptime_tick();

    {
        unsigned long sec = rtc_uptime_seconds();
        if (sec != last_clock_sec) {
            last_clock_sec = sec;
            int s;
            rtc_read(&clk_y, &clk_mo, &clk_d, &clk_h, &clk_mi, &s);
            clk_valid = 1;
            if (clk_mi != last_clock_min) {
                last_clock_min = clk_mi;
                want_frame = 1;          /* изменились часы на панели */
            }
        }
    }

    if (wins[WIN_IMAGE].open && !wins[WIN_IMAGE].minimized && image_app_tick(&img_app)) {
        content_dirty[WIN_IMAGE] = 1;
        want_frame = 1;
    }

    int handled_something = 0;

    int c = keyboard_poll();
    int kmods = keyboard_get_mods();
    if (c == -1) {
        c = usb_hid_kbd_poll();
        if (c != -1) {
            kmods = usb_hid_kbd_mods();
            if (!(kmods & 1)) c = keyboard_translate_layout(c);   /* RU/EN, как у PS/2; под Alt — латиница */
        }
    }
    {
        int cur_layout = keyboard_get_layout();
        if (cur_layout != last_layout) {
            last_layout = cur_layout;
            want_frame = 1;
        }
    }
    if (c != -1) {
        handled_something = 1;

        const wmc_bind_t *bind = wmc_match(&conf, (uint8_t)kmods, c);

        if (bind) {
            run_bind(bind);
        } else if (c == 27 && calendar_open) {
            calendar_open = 0;
        } else if (start_menu_open && (c == 27 || (c >= '1' && c <= '0' + START_MENU_ITEMS))) {
            /* меню приложений с клавиатуры: Esc закрывает, 1-4 запускают пункт */
            if (c != 27) spawn_kind(c - '1');
            start_menu_open = 0;
        } else if (c == '\t' && (focus < 0 || win_kind(focus) != K_TERMINAL)) {
            for (int step = 1; step <= WIN_COUNT; step++) {
                int cand = (focus < 0 ? 0 : focus + step) % WIN_COUNT;
                if (win_visible(cand)) {
                    set_focus_win(cand);
                    break;
                }
            }
        } else if (focus >= 0 && win_kind(focus) == K_TERMINAL) {
            terminal_app_handle_key(&terms[focus - WIN_TERM0], c);
            content_dirty[focus] = 1;
        } else if (focus >= 0 && win_kind(focus) == K_FILES) {
            files_app_handle_key(&files_apps[focus - WIN_FILES0], c);
            content_dirty[focus] = 1;
        } else if (focus == WIN_IMAGE) {
            image_app_handle_key(&img_app, c);
            content_dirty[WIN_IMAGE] = 1;
        } else if (focus == WIN_SETTINGS && c >= 0 && c <= 0xFF) {
            apply_settings_result(settings_app_handle_char(&settings, (char)c));
            content_dirty[WIN_SETTINGS] = 1;
        }
    }

    int cursor_moved = 0;
    int mouse_mul = (screen_w >= 1280) ? 2 : 1;
    mouse_event_t mev;
    while (mouse_poll(&mev) || usb_hid_mouse_poll(&mev)) {
        int dx = mev.dx * mouse_mul;
        int dy = mev.dy * mouse_mul;

        static int left_prev = 0;
        click_edge = mev.left && !left_prev;
        left_prev = mev.left;

        int old_x = mouse_x, old_y = mouse_y;
        mouse_x += dx;
        mouse_y += dy;
        if (mouse_x < 0) mouse_x = 0;
        if (mouse_y < 0) mouse_y = 0;
        if (mouse_x >= screen_w) mouse_x = screen_w - 1;
        if (mouse_y >= screen_h) mouse_y = screen_h - 1;

        if (mouse_x != old_x || mouse_y != old_y)
            cursor_moved = 1;

        if (mev.left) {
            handled_something = 1;
            if (dragging) {
                drag_target->x += dx;
                drag_target->y += dy;
            } else if (resizing) {
                int min_w = MIN_WIN_W * ui_scale;
                int min_h = MIN_WIN_H * ui_scale;
                if (min_w > screen_w) min_w = screen_w;
                if (min_h > screen_h - gui_taskbar_height(screen_h, theme))
                    min_h = screen_h - gui_taskbar_height(screen_h, theme);
                resize_target->w += dx;
                resize_target->h += dy;
                if (resize_target->w < min_w) resize_target->w = min_w;
                if (resize_target->h < min_h) resize_target->h = min_h;
            } else if (start_menu_open) {
                for (int i = 0; i < START_MENU_ITEMS; i++) {
                    int ix, iy, iw, ih;
                    gui_start_menu_item_rect(screen_w, screen_h, i, &ix, &iy, &iw, &ih);
                    if (gui_point_in_rect(mouse_x, mouse_y, ix, iy, iw, ih)) {
                        spawn_kind(i);          /* пункты меню идут в порядке видов приложений */
                        break;
                    }
                }
                start_menu_open = 0;
            } else {
                int tb_count = 0;
                for (int i = 0; i < WIN_COUNT; i++)
                    if (wins[i].open) tb_count++;

                int sx, sy, sw, sh;
                gui_start_button_rect(screen_w, screen_h, tb_count, &sx, &sy, &sw, &sh);

                int cx, cy, cw, ch;
                gui_clock_rect(screen_w, screen_h, &cx, &cy, &cw, &ch);

                if (calendar_open) {
                    if (gui_calendar_handle_click(screen_w, screen_h, mouse_x, mouse_y,
                                                  &cal_year, &cal_month)) {
                        /* клик внутри календаря обработан */
                    } else {
                        calendar_open = 0;
                    }
                } else if (gui_point_in_rect(mouse_x, mouse_y, cx, cy, cw, ch)) {
                    int y, mo, d, h, mi, s;
                    rtc_read(&y, &mo, &d, &h, &mi, &s);
                    cal_year = y;
                    cal_month = mo;
                    calendar_open = 1;
                    start_menu_open = 0;
                } else if (gui_point_in_rect(mouse_x, mouse_y, sx, sy, sw, sh)) {
                    start_menu_open = 1;
                } else {
                    int tb_hit = 0;
                    int tb_idx = 0;
                    for (int i = 0; i < WIN_COUNT; i++) {
                        if (!wins[i].open) continue;
                        int bx, by, bw, bh;
                        gui_taskbar_button_rect(screen_w, screen_h, tb_idx++, tb_count,
                                                &bx, &by, &bw, &bh);
                        if (gui_point_in_rect(mouse_x, mouse_y, bx, by, bw, bh)) {
                            if (tiling_on) {
                                set_focus_win(i);
                            } else if (wins[i].minimized) {
                                wins[i].minimized = 0;
                                set_focus_win(i);
                            } else if (focus == i) {
                                wins[i].minimized = 1;
                                set_focus_win(find_fallback_focus(i));
                            } else {
                                set_focus_win(i);
                            }
                            tb_hit = 1;
                            break;
                        }
                    }
                    if (!tb_hit) {
                        for (int i = WIN_COUNT - 1; i >= 0; i--) {
                            if (handle_window_click(z_order[i])) break;
                        }
                    }
                }
            }
        } else {
            if (dragging || resizing)
                handled_something = 1;
            dragging = 0;
            resizing = 0;
            drag_target = 0;
            resize_target = 0;
        }
    }

    if (handled_something || need_render || want_frame) {
        want_frame = 0;
        render_frame();
    } else if (cursor_moved) {
        cursor_only_update();
    }
}

static int net_pump_cb(void) {
    gui_step();
    for (int t = 0; t < N_TERM; t++)
        if (wins[WIN_TERM0 + t].open && terminal_app_cancel_requested(&terms[t])) return 1;
    return 0;
}

void gui_main(void) {
    hal_gfx_init();
#if defined(PROSHIVKA_GUI_W) && defined(PROSHIVKA_GUI_H)
    /* Стартовое разрешение из `make gui-run SCREEN_W=.. SCREEN_H=..`. Если режим
     * недоступен (нет VBE, Limine дал экран меньше), остаёмся на текущем. */
    hal_gfx_set_resolution(PROSHIVKA_GUI_W, PROSHIVKA_GUI_H);
#endif
    mouse_init();

    screen_w = hal_gfx_width();
    screen_h = hal_gfx_height();
    mouse_x = screen_w / 2;
    mouse_y = screen_h / 2;

    /* Начальные положения для плавающего режима: каскад. */
    for (int i = 0; i < WIN_COUNT; i++) {
        int k = win_kind(i);
        int n = (k == K_TERMINAL) ? i - WIN_TERM0 : (k == K_FILES) ? i - WIN_FILES0 : 0;
        int bx = (k == K_TERMINAL) ? 8 : (k == K_FILES) ? 30 : (k == K_IMAGE) ? 55 : 165;
        int by = (k == K_TERMINAL) ? 8 : (k == K_FILES) ? 16 : (k == K_IMAGE) ? 12 : 8;
        wins[i] = (gui_window_t){ bx + 10 * n, by + 10 * n, 150, 150, win_titles[i], 0, 0, 0, 0, 0, 0, 0, 0 };
    }

    load_conf();
    wmt_init(&tree, conf.default_split == 2 ? WMT_SPLIT_V : WMT_SPLIT_H);

    image_app_init(&img_app, &wins[WIN_IMAGE]);
    settings_app_init(&settings, &wins[WIN_SETTINGS], &desktop_bg);
    apply_ui_scale(auto_ui_scale(screen_w, screen_h));

    if (tiling_on) {
        for (int i = 0; i < conf.nauto; i++) {
            int k = kind_by_name(conf.autostart[i]);
            if (k >= 0) spawn_kind(k);
        }
    }

    render_frame();

    terminal_net_install(gui_request_redraw, net_pump_cb);

    for (;;)
        gui_step();
}
