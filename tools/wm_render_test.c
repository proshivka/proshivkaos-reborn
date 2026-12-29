/* tools/wm_render_test.c — хост-стенд для gui/wm.c.
 *
 * Подключает настоящий wm.c и настоящий графический стек (gfxfb, hal_gfx,
 * window, wallpaper, gconsole, шрифты), а приложения и «железо» заменяет
 * заглушками. Ввод — по сценарию. После КАЖДОГО шага цикла считается хеш
 * итогового кадра (задний буфер), поэтому два варианта wm.c/графики можно
 * сравнить пиксель в пиксель:
 *
 *   wm_render_test <сценарий> <WxH> hash     — по строке с хешем на шаг
 *   wm_render_test <сценарий> <WxH> bench    — время шага и число выданных пикселей
 *
 * Сборка и сравнение: make test-wm-render (см. Makefile).
 */
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* стартовое разрешение берётся из -DPROSHIVKA_GUI_W/H (см. цель в Makefile) */
#include "../gui/wm.c"

/* ---------------- заглушки «железа» ---------------- */

static uint32_t g_fb_mem[1920 * 1080];

void hal_gfx_init(void) {
    palette_init();
    gfxfb_bind(g_fb_mem, 1920, 1080, 1920 * 4, GFXFB_FMT_XRGB32);
}

int hal_gfx_set_resolution(int w, int h) {
    if (w <= 0 || h <= 0 || w > 1920 || h > 1080) return 0;
    gfxfb_bind(g_fb_mem, w, h, w * 4, GFXFB_FMT_XRGB32);
    return 1;
}

void hal_gfx_set_image_palette(const uint8_t *rgb_255, int count, int start_index) {
    palette_set_range(rgb_255, count, start_index);
}

int hal_gfx_is_vbe(void) { return 1; }

void hal_parallel(void (*fn)(void *arg, int part, int parts), void *arg) { fn(arg, 0, 1); }

uint64_t hal_time_us(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000u + (uint64_t)ts.tv_nsec / 1000u;
}

void rtc_read(int *y, int *mo, int *d, int *h, int *mi, int *s) {
    *y = 2026; *mo = 12; *d = 12; *h = 12; *mi = 34; *s = 0;
}
void rtc_uptime_tick(void) {}
unsigned long rtc_uptime_seconds(void) { return 0; }
long ramfs_read(const char *path, size_t off, void *buf, size_t len) {
    (void)path; (void)off; (void)buf; (void)len; return -1;
}

/* ---------------- заглушки приложений ---------------- */

static const gui_window_t *g_files_win[N_FILES], *g_img_win;
static int g_app_dark;

static void fill_content(const gui_window_t *w, uint8_t color) {
    int x, y, cw, ch;
    gui_window_content_rect(w, &x, &y, &cw, &ch);
    hal_gfx_fill_rect(x, y, cw, ch, color);
    /* пара «элементов», чтобы перекрытие было видно в хеше */
    hal_gfx_fill_rect(x + 2, y + 2, cw / 3, ch / 4, 4);
    hal_gfx_fill_rect(x + cw / 2, y + ch / 2, cw / 3, ch / 4, 2);
}

void terminal_app_init_colors(terminal_app_t *a, const gui_window_t *w, uint8_t fg, uint8_t bg) {
    gconsole_init(&a->console, w, fg, bg);
    gconsole_write(&a->console, "proshivkaOS terminal\nroot@proshivkaOS:/# ");
}
void terminal_app_handle_key(terminal_app_t *a, int key) {
    if (key == '\n') gconsole_write(&a->console, "\nfiles  notes.txt  wm.conf\nroot@proshivkaOS:/# ");
    else if (key >= 32 && key < 127) gconsole_putc(&a->console, (char)key);
}
int terminal_app_cancel_requested(const terminal_app_t *a) { (void)a; return 0; }
void terminal_net_install(void (*redraw)(void), int (*pump)(void)) { (void)redraw; (void)pump; }

void files_app_init(files_app_t *a, const gui_window_t *w, files_open_image_fn cb) { (void)cb; g_files_win[a - files_apps] = w; }
void files_app_set_theme(files_app_t *a, int dark, int scale, uint8_t fg, uint8_t bg) { (void)a; (void)scale; (void)fg; (void)bg; g_app_dark = dark; }
void files_app_render(files_app_t *a) { fill_content(g_files_win[a - files_apps], g_app_dark ? 8 : 7); }
int files_app_handle_click(files_app_t *a, int mx, int my) { (void)a; (void)mx; (void)my; return 0; }
int files_app_handle_key(files_app_t *a, int key) { (void)a; (void)key; return 0; }

void image_app_init(image_app_t *a, const gui_window_t *w) { (void)a; g_img_win = w; }
void image_app_set_theme(image_app_t *a, int dark, int scale) { (void)a; (void)dark; (void)scale; }
void image_app_open(image_app_t *a, const char *p) { (void)a; (void)p; }
void image_app_render(image_app_t *a) { (void)a; fill_content(g_img_win, 6); }
int image_app_handle_click(image_app_t *a, int mx, int my) { (void)a; (void)mx; (void)my; return 0; }
int image_app_handle_key(image_app_t *a, int key) { (void)a; (void)key; return 0; }
int image_app_tick(image_app_t *a) { (void)a; return 0; }

/* ---------------- сценарий и ввод ---------------- */

typedef struct { int key, mods, dx, dy, left; } step_t;   /* key=-1: нет; dx/dy/left: одно событие мыши */

#define MAX_STEPS 4096
static step_t g_steps[MAX_STEPS];
static int g_nsteps, g_cur = -1;
static int g_mods, g_layout;
static int g_mouse_pending, g_mouse_dx, g_mouse_dy, g_mouse_left, g_have_mouse;
static jmp_buf g_done;
static int g_bench;
static uint64_t g_t0, g_total_us, g_max_us;
static uint64_t g_total_px, g_total_written;
static int g_counted;

static uint32_t frame_hash(void) {
    const uint32_t *b = gfxfb_backbuffer32();
    int n = gfxfb_width() * gfxfb_height();
    uint32_t h = 2166136261u;
    for (int i = 0; i < n; i++) { h ^= b[i]; h *= 16777619u; }
    return h ^ (uint32_t)(gfxfb_width() * 7919 + gfxfb_height());
}

static void dump_ppm(const char *path) {
    FILE *f = fopen(path, "wb");
    if (!f) return;
    int w = gfxfb_width(), h = gfxfb_height();
    const uint32_t *b = gfxfb_backbuffer32();
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    for (int i = 0; i < w * h; i++) {
        unsigned char px[3] = { (b[i] >> 16) & 255, (b[i] >> 8) & 255, b[i] & 255 };
        fwrite(px, 1, 3, f);
    }
    fclose(f);
}

static int g_fb_bad;

static void end_of_step(void) {
    if (g_cur < 0) return;
    {   /* после каждого шага видеопамять обязана совпадать с задним буфером */
        int n = gfxfb_width() * gfxfb_height();
        if (memcmp(g_fb_mem, gfxfb_backbuffer32(), (size_t)n * 4) != 0) {
            if (!g_fb_bad) fprintf(stderr, "FB != BACKBUFFER at step %d\n", g_cur);
            g_fb_bad++;
        }
    }
    {   /* WM_STATE_STEP=n — вывести состояние окон на шаге n (для разбора расхождений) */
        const char *ss = getenv("WM_STATE_STEP");
        if (ss && atoi(ss) == g_cur) {
            for (int i = 0; i < WIN_COUNT; i++)
                if (wins[i].open)
                    fprintf(stderr, "win%d vis=%d rect=%d,%d %dx%d max=%d min=%d foc=%d\n", i, win_visible(i),
                            wins[i].x, wins[i].y, wins[i].w, wins[i].h, wins[i].maximized, wins[i].minimized, wins[i].focused);
            fprintf(stderr, "tiling=%d start=%d cal=%d mouse=%d,%d focus=%d\n", tiling_on, start_menu_open, calendar_open, mouse_x, mouse_y, focus);
        }
    }
    {   /* WM_DUMP_STEP=n WM_DUMP_FILE=путь — сохранить кадр шага n */
        const char *ds = getenv("WM_DUMP_STEP");
        if (ds && atoi(ds) == g_cur) dump_ppm(getenv("WM_DUMP_FILE") ? getenv("WM_DUMP_FILE") : "/tmp/frame.ppm");
    }
    uint64_t dt = hal_time_us() - g_t0;
    uint32_t us, px;
    gfxfb_last_present(&us, &px);
    if (g_bench) {
        g_total_us += dt; g_counted++;
        if (dt > g_max_us) g_max_us = dt;
        g_total_px += px;
        g_total_written += gfxfb_last_written();
    } else {
        printf("%d %08x\n", g_cur, frame_hash());
    }
}

static const char *g_scn;
static void build_scenario(void);
static void scn_fuzz(unsigned seed);

int keyboard_poll(void) {            /* вызывается ровно один раз в начале gui_step */
    if (g_cur < 0 && g_nsteps == 0) build_scenario();
    end_of_step();
    g_cur++;
    if (g_cur >= g_nsteps) longjmp(g_done, 1);
    const step_t *s = &g_steps[g_cur];
    g_mods = s->mods;
    g_have_mouse = (s->dx || s->dy || s->left != 0);
    g_mouse_dx = s->dx; g_mouse_dy = s->dy; g_mouse_left = s->left > 0;
    g_mouse_pending = g_have_mouse;
    g_t0 = hal_time_us();
    return s->key;
}
int keyboard_get_layout(void) { return g_layout; }
int keyboard_translate_layout(int c) { return c; }
int keyboard_get_mods(void) { return g_mods; }
void mouse_init(void) {}
int mouse_poll(mouse_event_t *ev) {
    if (!g_mouse_pending) return 0;
    g_mouse_pending = 0;
    ev->dx = g_mouse_dx; ev->dy = g_mouse_dy;
    ev->left = g_mouse_left; ev->right = ev->middle = 0;
    return 1;
}

/* ---------------- построение сценариев ---------------- */

static void add(int key, int mods, int dx, int dy, int left) {
    if (g_nsteps < MAX_STEPS) g_steps[g_nsteps++] = (step_t){ key, mods, dx, dy, left };
}
static void idle(int n)            { while (n--) add(-1, 0, 0, 0, -1); }
static void key(int k)             { add(k, 0, 0, 0, -1); }
static void alt(int k)             { add(k, WMC_MOD_ALT, 0, 0, -1); }
static void move(int dx, int dy)   { add(-1, 0, dx, dy, 0); }
static void press(int dx, int dy)  { add(-1, 0, dx, dy, 1); }
static void release(void)          { add(-1, 0, 0, 0, 0); }
static void text(const char *s)    { while (*s) key((unsigned char)*s++); }

/* Мышь стартует в центре экрана; чтобы попасть в нужную точку, сначала
 * загоняем курсор в левый верхний угол, потом ведём к цели. WM умножает сдвиг
 * мыши на 2 при ширине экрана от 1280 (см. mouse_mul в gui_step), учитываем. */
static void goto_xy(int x, int y) {
    int mul = (screen_w >= 1280) ? 2 : 1;
    for (int i = 0; i < 40; i++) move(-100, -100);
    int dx = x / mul, dy = y / mul;
    while (dx > 0 || dy > 0) {
        int sx = dx > 30 ? 30 : dx, sy = dy > 30 ? 30 : dy;
        move(sx, sy); dx -= sx; dy -= sy;
    }
}

static void scn_type(void) {
    idle(2); text("ls -la /etc"); key('\n'); text("cat wm.conf"); key('\n');
    for (int i = 0; i < 12; i++) { text("echo hello"); key('\n'); }
    idle(2);
}
/* Несколько окон одного приложения, переключение плавающего режима, меню по Alt+Space. */
static void scn_multi(void) {
    idle(2);
    alt('\n'); text("one"); alt('\n'); text("two"); key('\n'); alt('\n'); text("three");
    alt('e'); alt('e'); alt('s'); alt('i');
    alt('h'); text("x"); alt('l'); text("y");
    alt('f'); idle(2);                           /* плавающий режим: окна остаются на местах */
    alt('\n'); text("floating"); alt('q');
    alt('f'); idle(2);                           /* обратно в тайлинг */
    alt('v'); alt('\n'); alt('\n'); alt('\n');     /* четвёртый терминал, пятый уже не откроется */
    alt(' '); idle(1); key('2'); idle(1);         /* меню приложений: пункт «Проводник» */
    alt(' '); idle(1); key(27); idle(1);
    alt('q'); alt('q'); alt('q'); alt('q'); alt('q'); alt('q'); alt('q'); alt('q'); alt('q'); alt('q');
    alt('\n'); idle(2);
}

static void scn_tiling(void) {
    idle(2);
    alt('e'); alt('i'); alt('s');
    alt('h'); alt('l'); alt('j'); alt('k');
    alt('v'); alt('e'); alt('b'); alt(WMC_KEY_LEFT); alt(WMC_KEY_RIGHT);
    alt('='); alt('='); alt('-'); alt(']'); alt('[');
    alt('g'); idle(2); alt('g');
    alt('q'); alt('q'); alt('q'); alt('q'); alt('q');
    alt('\n'); text("abc"); idle(2);
}
static void scn_mouse(void) {
    idle(1);
    for (int i = 0; i < 30; i++) move(23, 11);
    for (int i = 0; i < 30; i++) move(-17, 9);
    int th = gui_taskbar_height(screen_h, theme);
    goto_xy(8, screen_h - th / 2);
    press(0, 0); release();                      /* «Пуск» */
    idle(1);
    int ix, iy, iw, ih;
    gui_start_menu_item_rect(screen_w, screen_h, 1, &ix, &iy, &iw, &ih);
    goto_xy(ix + iw / 2, iy + ih / 2);
    press(0, 0); release();                      /* пункт меню */
    idle(1);
    goto_xy(screen_w - 20, screen_h - th / 2);
    press(0, 0); release();                      /* часы -> календарь */
    idle(1);
    goto_xy(screen_w / 2, screen_h / 2);
    press(0, 0); release();                      /* закрыть календарь */
    idle(2);
}
static void scn_settings(void) {
    idle(1);
    alt('s'); idle(1);
    key('n'); idle(1);                           /* Win11 светлая */
    alt('e'); alt('s'); key('m'); idle(1);       /* Win11 тёмная (Alt+s возвращает фокус настройкам) */
    key('d'); idle(1); key('l'); idle(1); key('5'); idle(1); key('6'); idle(1);
    key(']'); idle(1); key('['); idle(1);        /* страницы */
    key('c'); idle(1);                           /* 800x600 */
    key('w'); idle(1); text("ab");
    key('f'); idle(1);                           /* 1920x1080 */
    key('3'); idle(1); key('w'); idle(1); alt('i'); idle(1); alt('q'); idle(1);
}
/* Снимок окна «Настройки»: shot_<вариант>. Кадр сохраняется через WM_DUMP_STEP. */
static void scn_shot(const char *v) {
    idle(1);
    alt('s'); idle(1);
    if (strchr(v, 'n')) key('n');
    if (strchr(v, 'm')) key('m');
    if (strchr(v, 'd')) key('d');
    if (strchr(v, '3')) key('3');
    if (strchr(v, 'S')) key('6');
    if (strchr(v, 'p')) key(']');
    alt('g');                                    /* на весь экран, чтобы окно было крупным */
    idle(2);
}
/* только плавающий режим */
static void scn_float(void) {
    idle(1);
    /* окна открываем через «Пуск» */
    int th = gui_taskbar_height(screen_h, theme);
    for (int n = 0; n < 3; n++) {
        goto_xy(8, screen_h - th / 2);
        press(0, 0); release();
        int ix, iy, iw, ih;
        gui_start_menu_item_rect(screen_w, screen_h, n, &ix, &iy, &iw, &ih);
        goto_xy(ix + iw / 2, iy + ih / 2);
        press(0, 0); release();
    }
    idle(1);
    /* тянем окно за заголовок */
    static const int ids[3] = { WIN_TERM0, WIN_FILES0, WIN_IMAGE };
    for (int k = 0; k < 3; k++) {
        int w = ids[k];
        int tx = wins[w].x + wins[w].w / 2, ty = wins[w].y + 3 * ui_scale;
        goto_xy(tx, ty);
        press(0, 0);
        for (int i = 0; i < 25; i++) press(7, 4);
        for (int i = 0; i < 25; i++) press(-5, 6);
        release();
        idle(1);
    }
    /* ресайз за угол */
    {
        int gx = wins[WIN_FILES0].x + wins[WIN_FILES0].w - 2, gy = wins[WIN_FILES0].y + wins[WIN_FILES0].h - 2;
        goto_xy(gx, gy);
        press(0, 0);
        for (int i = 0; i < 15; i++) press(6, 5);
        for (int i = 0; i < 25; i++) press(-6, -5);
        release();
        idle(1);
    }
    text("xyz"); key('\t'); text("q"); idle(2);
}

/* Сценарии, которым нужна геометрия WM (меню, окна), строятся лениво — после
 * инициализации внутри gui_main(). */
static void build_scenario(void) {
    if      (!strcmp(g_scn, "type"))     scn_type();
    else if (!strcmp(g_scn, "tiling"))   scn_tiling();
    else if (!strcmp(g_scn, "multi"))    scn_multi();
    else if (!strcmp(g_scn, "mouse"))    scn_mouse();
    else if (!strcmp(g_scn, "settings")) scn_settings();
    else if (!strcmp(g_scn, "float"))    scn_float();
    else if (!strncmp(g_scn, "shot_", 5))  scn_shot(g_scn + 5);
    else if (!strncmp(g_scn, "fuzz", 4))  scn_fuzz((unsigned)atoi(g_scn + 4));
    else if (!strncmp(g_scn, "ffuzz", 5)) scn_fuzz((unsigned)atoi(g_scn + 5));
    else { fprintf(stderr, "unknown scenario\n"); exit(2); }
}


/* Случайный сценарий: клавиши, Alt-привязки, движения и перетаскивания мышью,
 * клики по панели/меню/календарю, смена тем. Одно зерно — одна и та же
 * последовательность, поэтому два варианта WM сравниваются честно. */
static unsigned g_rng;
static unsigned rnd(unsigned n) { g_rng = g_rng * 1664525u + 1013904223u; return (g_rng >> 8) % n; }

static void scn_fuzz(unsigned seed) {
    g_rng = seed * 2654435761u + 12345u;
    static const int alts[] = { '\n', '\n', 'e', 'e', 'i', 's', 'h', 'j', 'k', 'l', 'b', 'v', 'f', 'g', ' ', 'q', '=', '-', ']', '[',
                               WMC_KEY_LEFT, WMC_KEY_RIGHT, WMC_KEY_UP, WMC_KEY_DOWN, 'c' };
    static const char sett[] = { 'w', 'n', 'm', 'd', 'l', '1', '3', '5', '6', '[', ']', 'c', 'b' };
    int th = gui_taskbar_height(screen_h, theme);
    idle(2);
    for (int n = 0; n < 220; n++) {
        switch (rnd(12)) {
        case 0: case 1: key(32 + rnd(90)); break;
        case 2: key('\n'); break;
        case 3: case 4: alt(alts[rnd(sizeof alts / sizeof alts[0])]); break;
        case 5: key(sett[rnd(sizeof sett)]); break;
        case 6: key('\t'); break;
        case 7: {                                       /* перемещение мыши */
            int k = 1 + rnd(12);
            for (int i = 0; i < k; i++) move((int)rnd(81) - 40, (int)rnd(81) - 40);
            break;
        }
        case 8: {                                       /* клик в случайной точке */
            goto_xy(rnd(screen_w - 2), rnd(screen_h - 2));
            press(0, 0); release();
            break;
        }
        case 9: {                                       /* перетаскивание */
            goto_xy(rnd(screen_w - 2), rnd(screen_h - 2));
            press(0, 0);
            int k = 3 + rnd(20), dx = (int)rnd(31) - 15, dy = (int)rnd(31) - 15;
            for (int i = 0; i < k; i++) press(dx, dy);
            release();
            break;
        }
        case 10: {                                      /* панель: «Пуск», часы, кнопки */
            int pick = rnd(3);
            int x = pick == 0 ? 10 : pick == 1 ? screen_w - 20 : 80 + (int)rnd(200);
            goto_xy(x, screen_h - th / 2);
            press(0, 0); release();
            break;
        }
        default: idle(1 + rnd(2)); break;
        }
    }
    idle(2);
}

/* ---------------- main ---------------- */

int main(int argc, char **argv) {
    g_scn = argc > 1 ? argv[1] : "type";
    const char *res = argc > 2 ? argv[2] : "1280x720";
    g_bench = argc > 3 && !strcmp(argv[3], "bench");
    int W = 1280, H = 720;
    sscanf(res, "%dx%d", &W, &H);

    if (!strcmp(g_scn, "float") || !strncmp(g_scn, "ffuzz", 5)) tiling_on = 0;

    if (setjmp(g_done) == 0)
        gui_main();                       /* выходим по longjmp, когда сценарий кончился */

    if (getenv("WM_DEBUG")) {
        for (int i = 0; i < WIN_COUNT; i++)
            fprintf(stderr, "win%d open=%d vis=%d rect=%d,%d %dx%d focused=%d\n", i, wins[i].open, win_visible(i), wins[i].x, wins[i].y, wins[i].w, wins[i].h, wins[i].focused);
        fprintf(stderr, "start_menu=%d calendar=%d mouse=%d,%d screen=%dx%d scale=%d\n", start_menu_open, calendar_open, mouse_x, mouse_y, screen_w, screen_h, ui_scale);
    }
    if (g_bench) {
        printf("%-9s %-9s steps=%d avg=%.0fus max=%lluus dirty=%.0f written=%.0f px/step%s\n",
               g_scn, res, g_counted, g_counted ? (double)g_total_us / g_counted : 0.0,
               (unsigned long long)g_max_us, g_counted ? (double)g_total_px / g_counted : 0.0,
               g_counted ? (double)g_total_written / g_counted : 0.0, g_fb_bad ? "  FB-MISMATCH" : "");
    }
    return 0;
}
