/* gui/settings_app.c — "Настройки" в стиле Windows 11. См. settings_app.h.
 *
 * Всё рисуется истинным цветом (rgb), а не палитрой интерфейса: оформление окна
 * настроек светлое или тёмное в зависимости от темы системы, но выглядит одинаково
 * и в классических темах, и в Windows 11.
 */
#include "settings_app.h"
#include "hal_gfx.h"
#include "gfxfb.h"
#include "font.h"

/* Цвета, которые можно выбрать для рабочего стола (индексы палитры интерфейса). */
static const uint8_t k_desktop_colors[4] = { GFX_CYAN, GFX_GREEN, GFX_LIGHT_BLUE, GFX_DARK_GREY };

#define HIT_PAGE_BASE  100      /* внутренние коды: страница = 100 + номер */
#define HIT_COLOR_BASE 200      /* цвет рабочего стола = 200 + номер в k_desktop_colors */

typedef struct {
    uint32_t bg, card, border, text, dim, accent, on_accent, ring, seg;
} pal_t;

static void get_pal(int dark, pal_t *p) {
    if (dark) {
        *p = (pal_t){ 0x202020, 0x2B2B2B, 0x3C3C3C, 0xFFFFFF, 0xB0B0B0,
                      0x60CDFF, 0x000000, 0x9A9A9A, 0x383838 };
    } else {
        *p = (pal_t){ 0xF3F3F3, 0xFFFFFF, 0xE2E2E2, 0x1A1A1A, 0x5E5E5E,
                      0x0067C0, 0xFFFFFF, 0x8A8A8A, 0xF0F0F0 };
    }
}

/* ---------------- текст ---------------- */

static int face_idx(int s) { return s < 1 ? 1 : (s >= FONT_SCALES ? FONT_SCALES - 1 : s); }

static void text(int x, int y, const char *str, uint32_t rgb, int s) {
    font_draw(&g_font_ui[face_idx(s)], x, y, s, str, rgb);
}

static int text_w(const char *str, int s) { return hal_gfx_string_width(str, s); }

/* "1280 x 720" без snprintf. */
static void fmt_res(char *out, int w, int h) {
    char tmp[12];
    int n = 0, o = 0;
    for (int k = 0; k < 2; k++) {
        int v = k == 0 ? w : h;
        n = 0;
        if (v <= 0) tmp[n++] = '0';
        while (v > 0 && n < 11) { tmp[n++] = (char)('0' + v % 10); v /= 10; }
        while (n > 0) out[o++] = tmp[--n];
        if (k == 0) { out[o++] = ' '; out[o++] = 'x'; out[o++] = ' '; }
    }
    out[o] = 0;
}

/* ---------------- примитивы ---------------- */

static void rrect(int x, int y, int w, int h, uint32_t rgb, int r) {
    if (w <= 0 || h <= 0) return;
    if (r > w / 2) r = w / 2;
    if (r > h / 2) r = h / 2;
    hal_gfx_fill_rounded_rect_rgb(x, y, w, h, rgb, r, 255);
}

/* Карточка: рамка в 1 px и заливка. */
static void card(int x, int y, int w, int h, const pal_t *p, int s) {
    rrect(x, y, w, h, p->border, 3 * s);
    rrect(x + 1, y + 1, w - 2, h - 2, p->card, 3 * s - 1);
}

static void add_hit(settings_app_t *a, int x, int y, int w, int h, int code) {
    if (a->nhits >= SETTINGS_MAX_HITS) return;
    a->hit[a->nhits++] = (settings_hit_t){ x, y, w, h, code };
}

/* Радиокнопка диаметром d: кольцо, внутри — точка цвета акцента, если выбрана. */
static void radio(int x, int y, int d, int selected, const pal_t *p) {
    if (selected) {
        int t = d / 6 > 0 ? d / 6 : 1;                 /* толщина кольца */
        int inner = d - 2 * t;
        int dot = inner / 2;
        rrect(x, y, d, d, p->accent, d / 2);
        rrect(x + t, y + t, inner, inner, p->card, inner / 2);
        rrect(x + (d - dot) / 2, y + (d - dot) / 2, dot, dot, p->accent, dot / 2);
    } else {
        rrect(x, y, d, d, p->ring, d / 2);
        rrect(x + 1, y + 1, d - 2, d - 2, p->card, d / 2);
    }
}

/* Переключатель: капсула w x h и ползунок. */
static void toggle(int x, int y, int w, int h, int on, const pal_t *p) {
    if (on) {
        rrect(x, y, w, h, p->accent, h / 2);
        int k = h - 4;
        rrect(x + w - k - 2, y + 2, k, k, p->on_accent, k / 2);
    } else {
        rrect(x, y, w, h, p->ring, h / 2);
        rrect(x + 1, y + 1, w - 2, h - 2, p->card, h / 2);
        int k = h - 6;
        rrect(x + 3, y + 3, k, k, p->ring, k / 2);
    }
}

/* ---------------- страницы ---------------- */

typedef struct { int x, w, s, th; const pal_t *p; settings_app_t *a; } ctx_t;

/* Строка карточки с радиокнопкой и подписью; возвращает высоту строки. */
static int radio_row(ctx_t *c, int y, const char *label, int selected, int code) {
    int s = c->s, rh = c->th + 7 * s, d = 7 * s;
    if (selected)
        rrect(c->x + 2, y, c->w - 4, rh, c->p->seg, 2 * s);       /* подсветка выбранной строки */
    radio(c->x + 6 * s, y + (rh - d) / 2, d, selected, c->p);
    text(c->x + 6 * s + d + 5 * s, y + (rh - c->th) / 2, label, c->p->text, s);
    add_hit(c->a, c->x, y, c->w, rh, code);
    return rh;
}

static int page_look(ctx_t *c, int y) {
    settings_app_t *a = c->a;
    int s = c->s, th = c->th, pad = 5 * s;
    const pal_t *p = c->p;

    /* Карточка «Тема» */
    int rh = th + 7 * s;
    int h1 = pad + th + 2 * s + 4 * rh + pad / 2;
    card(c->x, y, c->w, h1, p, s);
    text(c->x + 6 * s, y + pad, "Тема", p->dim, s);
    int ry = y + pad + th + 2 * s;
    ry += radio_row(c, ry, "Светлая",           a->theme == GUI_THEME_XP_LIGHT,    SETTINGS_THEME_LIGHT);
    ry += radio_row(c, ry, "Тёмная",            a->theme == GUI_THEME_XP_DARK,     SETTINGS_THEME_DARK);
    ry += radio_row(c, ry, "Windows 11",        a->theme == GUI_THEME_WIN11_LIGHT, SETTINGS_THEME_WIN11);
         radio_row(c, ry, "Windows 11 тёмная",  a->theme == GUI_THEME_WIN11_DARK,  SETTINGS_THEME_WIN11_DARK);
    y += h1 + 4 * s;

    /* Карточка «Рабочий стол»: переключатель обоев и выбор цвета */
    int row = th + 9 * s;
    int h2 = pad + th + 2 * s + 2 * row + pad / 2;
    card(c->x, y, c->w, h2, p, s);
    text(c->x + 6 * s, y + pad, "Рабочий стол", p->dim, s);
    ry = y + pad + th + 2 * s;

    /* строка «Обои» */
    text(c->x + 6 * s, ry + (row - th) / 2, "Обои", p->text, s);
    int tw = 16 * s, tgh = 8 * s;
    toggle(c->x + c->w - tw - 6 * s, ry + (row - tgh) / 2, tw, tgh, a->wallpaper, p);
    add_hit(a, c->x, ry, c->w, row, a->wallpaper ? SETTINGS_COLOR_CHANGED : SETTINGS_WALLPAPER);
    ry += row;

    /* строка «Цвет» с четырьмя образцами */
    text(c->x + 6 * s, ry + (row - th) / 2, "Цвет", a->wallpaper ? p->dim : p->text, s);
    int sw = 9 * s, gap = 3 * s;
    int sx = c->x + c->w - 6 * s - 4 * sw - 3 * gap;
    for (int i = 0; i < 4; i++) {
        int x = sx + i * (sw + gap), yy = ry + (row - sw) / 2;
        int cur = (!a->wallpaper && *a->desktop_bg == k_desktop_colors[i]);
        if (cur) rrect(x - 2, yy - 2, sw + 4, sw + 4, p->accent, 3 * s);
        rrect(x, yy, sw, sw, p->border, 2 * s);
        rrect(x + 1, yy + 1, sw - 2, sw - 2, hal_gfx_palette_rgb(k_desktop_colors[i]), 2 * s - 1);
        add_hit(a, x - 2, yy - 2, sw + 4, sw + 4, HIT_COLOR_BASE + i);
    }
    return y + h2;
}

static int page_display(ctx_t *c, int y) {
    settings_app_t *a = c->a;
    int s = c->s, th = c->th, pad = 5 * s;
    const pal_t *p = c->p;

    static const struct { int w, h, code; const char *name; } modes[5] = {
        { 320, 200,  SETTINGS_RES_320x200,   "320 x 200"   },
        { 640, 480,  SETTINGS_RES_640x480,   "640 x 480"   },
        { 800, 600,  SETTINGS_RES_800x600,   "800 x 600"   },
        { 1440, 900, SETTINGS_RES_1440x900,  "1440 x 900"  },
        { 1920, 1080, SETTINGS_RES_1920x1080, "1920 x 1080" },
    };

    int rh = th + 7 * s;
    int h1 = pad + th + 2 * s + 5 * rh + pad / 2;
    card(c->x, y, c->w, h1, p, s);
    text(c->x + 6 * s, y + pad, "Разрешение экрана", p->dim, s);
    {   /* текущее разрешение справа в заголовке: его может не быть среди пунктов */
        char cur[28];
        fmt_res(cur, a->res_w, a->res_h);
        text(c->x + c->w - 6 * s - text_w(cur, s), y + pad, cur, p->dim, s);
    }
    int ry = y + pad + th + 2 * s;
    for (int i = 0; i < 5; i++)
        ry += radio_row(c, ry, modes[i].name, a->res_w == modes[i].w && a->res_h == modes[i].h, modes[i].code);
    y += h1 + 4 * s;

    /* Масштаб интерфейса: сегментный переключатель */
    int seg_h = th + 8 * s;
    int h2 = pad + th + 3 * s + seg_h + pad;
    card(c->x, y, c->w, h2, p, s);
    text(c->x + 6 * s, y + pad, "Масштаб интерфейса", p->dim, s);
    int sx = c->x + 6 * s, sw_total = c->w - 12 * s, sy = y + pad + th + 3 * s;
    rrect(sx, sy, sw_total, seg_h, p->border, 3 * s);
    rrect(sx + 1, sy + 1, sw_total - 2, seg_h - 2, p->seg, 3 * s - 1);
    static const char *const names[3] = { "100%", "200%", "300%" };
    for (int i = 0; i < 3; i++) {
        int x0 = sx + sw_total * i / 3, x1 = sx + sw_total * (i + 1) / 3;
        int sel = (a->scale == i + 1);
        if (sel) rrect(x0 + 2, sy + 2, x1 - x0 - 4, seg_h - 4, p->accent, 2 * s);
        int tw = text_w(names[i], s);
        text(x0 + (x1 - x0 - tw) / 2, sy + (seg_h - th) / 2, names[i], sel ? p->on_accent : p->text, s);
        add_hit(a, x0, sy, x1 - x0, seg_h, SETTINGS_SCALE_1 + i);
    }
    return y + h2;
}

void settings_app_render(settings_app_t *a) {
    int cx, cy, cw, ch;
    gui_window_content_rect(a->win, &cx, &cy, &cw, &ch);
    int s = a->scale < 1 ? 1 : (a->scale > 3 ? 3 : a->scale);
    int th = FONT_H * s;
    pal_t p;
    get_pal(a->dark, &p);

    gfxfb_set_clip(cx, cy, cw, ch);
    a->nhits = 0;
    hal_gfx_fill_rect_rgb(cx, cy, cw, ch, p.bg);

    /* ---- навигация слева ---- */
    int nw = 42 * s;
    if (nw > cw / 3) nw = cw / 3;
    static const char *const pages[2] = { "Вид", "Экран" };
    int iy = cy + 6 * s, ih = th + 8 * s;
    for (int i = 0; i < 2; i++) {
        int sel = (a->page == i);
        if (sel) {
            rrect(cx + 3 * s, iy, nw - 6 * s, ih, p.seg, 3 * s);
            rrect(cx + 3 * s, iy + (ih - 6 * s) / 2, 2 * s, 6 * s, p.accent, s);   /* метка выбранной страницы */
        }
        text(cx + 3 * s + 6 * s, iy + (ih - th) / 2, pages[i], p.text, s);
        add_hit(a, cx, iy, nw, ih, HIT_PAGE_BASE + i);
        iy += ih + 2 * s;
    }

    /* ---- содержимое страницы ---- */
    int x0 = cx + nw + 4 * s;
    int w0 = cw - nw - 4 * s - 6 * s;
    int ts = s + 1;                                  /* заголовок страницы крупнее */
    int y = cy + 6 * s;
    text(x0, y, a->page == 0 ? "Персонализация" : "Экран", p.text, ts);
    y += FONT_H * ts + 5 * s;

    ctx_t c = { x0, w0, s, th, &p, a };
    if (w0 > 20 * s) {
        if (a->page == 0) page_look(&c, y);
        else              page_display(&c, y);
    }

    gfxfb_reset_clip();
}

/* ---------------- ввод ---------------- */

void settings_app_init(settings_app_t *a, const gui_window_t *win, uint8_t *desktop_bg) {
    a->win = win;
    a->desktop_bg = desktop_bg;
    a->page = 0;
    a->theme = GUI_THEME_XP_LIGHT;
    a->wallpaper = 1;
    a->res_w = 0; a->res_h = 0;
    a->scale = 1;
    a->dark = 0;
    a->nhits = 0;
}

void settings_app_set_state(settings_app_t *a, int theme, int wallpaper,
                            int res_w, int res_h, int scale, int dark) {
    a->theme = theme;
    a->wallpaper = wallpaper;
    a->res_w = res_w; a->res_h = res_h;
    a->scale = scale;
    a->dark = dark;
}

int settings_app_handle_click(settings_app_t *a, int mx, int my) {
    for (int i = 0; i < a->nhits; i++) {
        const settings_hit_t *h = &a->hit[i];
        if (mx < h->x || my < h->y || mx >= h->x + h->w || my >= h->y + h->h) continue;
        if (h->code >= HIT_COLOR_BASE) {
            *a->desktop_bg = k_desktop_colors[h->code - HIT_COLOR_BASE];
            return SETTINGS_COLOR_CHANGED;
        }
        if (h->code >= HIT_PAGE_BASE) {
            a->page = h->code - HIT_PAGE_BASE;
            return SETTINGS_NOTHING;
        }
        return h->code;
    }
    return SETTINGS_NOTHING;
}

int settings_app_handle_char(settings_app_t *a, char c) {
    switch (c) {
        case 'l': case 'L': return SETTINGS_THEME_LIGHT;
        case 'd': case 'D': return SETTINGS_THEME_DARK;
        case 'n': case 'N': return SETTINGS_THEME_WIN11;
        case 'm': case 'M': return SETTINGS_THEME_WIN11_DARK;

        case 'w': case 'W': return SETTINGS_WALLPAPER;

        case '1': *a->desktop_bg = GFX_CYAN;       return SETTINGS_COLOR_CHANGED;
        case '2': *a->desktop_bg = GFX_GREEN;      return SETTINGS_COLOR_CHANGED;
        case '3': *a->desktop_bg = GFX_LIGHT_BLUE; return SETTINGS_COLOR_CHANGED;
        case '4': *a->desktop_bg = GFX_DARK_GREY;  return SETTINGS_COLOR_CHANGED;

        case 'a': case 'A': return SETTINGS_RES_320x200;
        case 'b': case 'B': return SETTINGS_RES_640x480;
        case 'c': case 'C': return SETTINGS_RES_800x600;
        case 'e': case 'E': return SETTINGS_RES_1440x900;
        case 'f': case 'F': return SETTINGS_RES_1920x1080;

        case '5': return SETTINGS_SCALE_1;
        case '6': return SETTINGS_SCALE_2;
        case '7': return SETTINGS_SCALE_3;

        case '\t': case '[': case ']':      /* смена страницы с клавиатуры */
            a->page = !a->page;
            return SETTINGS_NOTHING;
        default: return SETTINGS_NOTHING;
    }
}
