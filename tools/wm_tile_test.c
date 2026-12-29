/* tools/wm_tile_test.c — хост-тест gui/wm_tile.c и gui/wm_conf.c.
 *   cc -std=c11 -Wall -Wextra -I gui tools/wm_tile_test.c gui/wm_tile.c gui/wm_conf.c -o /tmp/wm_tile_test && /tmp/wm_tile_test
 */
#include <stdio.h>
#include <string.h>
#include "wm_tile.h"
#include "wm_conf.h"

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); fails++; } } while (0)

static void rect(wmt_tree_t *t, int win, int *x, int *y, int *w, int *h) {
    CHECK(wmt_rect(t, win, x, y, w, h));
}

static void test_split_h(void) {
    wmt_tree_t t; wmt_init(&t, WMT_SPLIT_H);
    int x, y, w, h;
    CHECK(wmt_open(&t, 0) == 0);
    wmt_layout(&t, 0, 0, 1000, 600, 0);
    rect(&t, 0, &x, &y, &w, &h); CHECK(x == 0 && w == 1000 && h == 600);

    CHECK(wmt_open(&t, 1) == 0);               /* делит пополам */
    wmt_layout(&t, 0, 0, 1000, 600, 0);
    rect(&t, 0, &x, &y, &w, &h); CHECK(x == 0 && w == 500);
    rect(&t, 1, &x, &y, &w, &h); CHECK(x == 500 && w == 500);

    CHECK(wmt_open(&t, 2) == 0);               /* делит место окна 1: 250/250 */
    wmt_layout(&t, 0, 0, 1000, 600, 0);
    rect(&t, 0, &x, &y, &w, &h); CHECK(w == 500);
    rect(&t, 1, &x, &y, &w, &h); CHECK(x == 500 && w == 250);
    rect(&t, 2, &x, &y, &w, &h); CHECK(x == 750 && w == 250);
    CHECK(wmt_focused_win(&t) == 2);
    CHECK(wmt_open(&t, 2) == -1);              /* дубликат */
}

static void test_split_v_wrap(void) {
    wmt_tree_t t; wmt_init(&t, WMT_SPLIT_H);
    int x, y, w, h;
    wmt_open(&t, 0); wmt_open(&t, 1);
    wmt_split(&t, WMT_SPLIT_V);                /* следующее окно — под окном 1 */
    CHECK(wmt_open(&t, 2) == 0);
    wmt_layout(&t, 0, 0, 1000, 600, 0);
    rect(&t, 0, &x, &y, &w, &h); CHECK(x == 0 && w == 500 && h == 600);
    rect(&t, 1, &x, &y, &w, &h); CHECK(x == 500 && y == 0 && w == 500 && h == 300);
    rect(&t, 2, &x, &y, &w, &h); CHECK(x == 500 && y == 300 && w == 500 && h == 300);

    /* навигация */
    CHECK(wmt_focus_dir(&t, WMT_UP) == 0 && wmt_focused_win(&t) == 1);
    CHECK(wmt_focus_dir(&t, WMT_UP) == -1);
    CHECK(wmt_focus_dir(&t, WMT_LEFT) == 0 && wmt_focused_win(&t) == 0);
    CHECK(wmt_focus_dir(&t, WMT_RIGHT) == 0);  /* из окна 0 вправо: ближайшее по перекрытию */
    CHECK(wmt_focused_win(&t) == 1 || wmt_focused_win(&t) == 2);

    /* swap */
    wmt_focus_win(&t, 0);
    CHECK(wmt_move_dir(&t, WMT_RIGHT) == 0);
    wmt_layout(&t, 0, 0, 1000, 600, 0);
    CHECK(wmt_at(&t, 900, 100) == 0);          /* окно 0 теперь справа вверху */
    CHECK(wmt_focused_win(&t) == 0);           /* фокус едет вместе с окном */
    rect(&t, 0, &x, &y, &w, &h); CHECK(x == 500);
}

static void test_close_collapse(void) {
    wmt_tree_t t; wmt_init(&t, WMT_SPLIT_H);
    int x, y, w, h;
    wmt_open(&t, 0); wmt_open(&t, 1);
    wmt_split(&t, WMT_SPLIT_V); wmt_open(&t, 2);

    CHECK(wmt_close(&t, 2) == 0);              /* V-контейнер схлопывается в окно 1 */
    wmt_layout(&t, 0, 0, 1000, 600, 0);
    rect(&t, 1, &x, &y, &w, &h); CHECK(x == 500 && w == 500 && h == 600);
    CHECK(wmt_focused_win(&t) == 1);

    CHECK(wmt_close(&t, 0) == 0);              /* остаётся один — на весь экран */
    wmt_layout(&t, 0, 0, 1000, 600, 0);
    rect(&t, 1, &x, &y, &w, &h); CHECK(x == 0 && w == 1000);

    CHECK(wmt_close(&t, 1) == 0);
    CHECK(t.root == WMT_NONE && t.focus == WMT_NONE);
    CHECK(wmt_close(&t, 1) == -1);
    CHECK(wmt_open(&t, 5) == 0);               /* дерево пригодно после опустошения */
}

static void test_resize_fullscreen_gaps(void) {
    wmt_tree_t t; wmt_init(&t, WMT_SPLIT_H);
    int x, y, w, h;
    wmt_open(&t, 0); wmt_open(&t, 1);
    wmt_focus_win(&t, 0);
    CHECK(wmt_resize(&t, WMT_RIGHT, 10) == 0); /* окно 0 растёт на 10% */
    wmt_layout(&t, 0, 0, 1000, 600, 0);
    rect(&t, 0, &x, &y, &w, &h); CHECK(w == 600);
    rect(&t, 1, &x, &y, &w, &h); CHECK(x == 600 && w == 400);
    CHECK(wmt_resize(&t, WMT_LEFT, 10) == -1); /* слева соседа нет */
    CHECK(wmt_resize(&t, WMT_DOWN, 10) == -1); /* нет V-контейнера */
    for (int i = 0; i < 20; i++) wmt_resize(&t, WMT_RIGHT, 10);
    wmt_layout(&t, 0, 0, 1000, 600, 0);
    rect(&t, 1, &x, &y, &w, &h); CHECK(w >= 50);   /* минимум 5% */

    wmt_layout(&t, 0, 0, 1000, 600, 4);        /* gap */
    rect(&t, 1, &x, &y, &w, &h); CHECK(y == 4 && h == 592);

    wmt_toggle_fullscreen(&t);                  /* фокус на окне 0 */
    wmt_layout(&t, 0, 0, 1000, 600, 4);
    rect(&t, 0, &x, &y, &w, &h); CHECK(w == 1000 && h == 600);
    CHECK(!wmt_rect(&t, 1, 0, 0, 0, 0));
    wmt_toggle_fullscreen(&t);
    wmt_layout(&t, 0, 0, 1000, 600, 0);
    CHECK(wmt_rect(&t, 1, 0, 0, 0, 0));
}

static void test_pool_limit(void) {
    wmt_tree_t t; wmt_init(&t, WMT_SPLIT_H);
    int opened = 0;
    for (int i = 0; i < 40; i++) {
        if (i % 2) wmt_split(&t, WMT_SPLIT_V); else wmt_split(&t, WMT_SPLIT_H);
        if (wmt_open(&t, i) == 0) opened++;
    }
    CHECK(opened >= 16 && opened < 40);
    wmt_layout(&t, 0, 0, 1920, 1080, 2);
    for (int i = 0; i < 40; i++) {
        int w = 0, h = 0;
        if (wmt_rect(&t, i, 0, 0, &w, &h)) CHECK(w > 0 && h > 0);
    }
    for (int i = 0; i < 40; i++) wmt_close(&t, i);
    CHECK(t.root == WMT_NONE);
    int used = 0; for (int i = 0; i < WMT_MAX_NODES; i++) used += t.n[i].used;
    CHECK(used == 0);                          /* утечек узлов нет */
}

static void test_conf(void) {
    wmc_conf_t c; int err;
    wmc_defaults(&c);
    CHECK(c.gap == 2 && c.nauto == 1 && c.nbinds >= 20);

    const wmc_bind_t *b = wmc_match(&c, WMC_MOD_ALT, '\n');
    CHECK(b && b->cmd == WMC_CMD_EXEC && !strcmp(b->str, "terminal"));
    b = wmc_match(&c, WMC_MOD_ALT, WMC_KEY_LEFT);
    CHECK(b && b->cmd == WMC_CMD_MOVE && b->arg == 0);
    b = wmc_match(&c, WMC_MOD_ALT | WMC_MOD_SHIFT, '=');   /* Shift у символа игнорируется */
    CHECK(b && b->cmd == WMC_CMD_RESIZE && b->arg2 == 5);
    CHECK(wmc_match(&c, 0, 'h') == 0);
    b = wmc_match(&c, WMC_MOD_ALT, 'f');  CHECK(b && b->cmd == WMC_CMD_FLOAT);
    b = wmc_match(&c, WMC_MOD_ALT, 'g');  CHECK(b && b->cmd == WMC_CMD_FULLSCREEN);
    b = wmc_match(&c, WMC_MOD_ALT, ' ');  CHECK(b && b->cmd == WMC_CMD_MENU);

    const char *user =
        "# мой конфиг\n"
        "set $m Alt\n"
        "gaps 6\n"
        "bind $m+h focus up\n"          /* переопределяет умолчание */
        "bind $m+Shift+x kill\n"
        "bind Ctrl+q kill\n"            /* ошибка: Ctrl не поддерживается */
        "bind $nope+q kill\n"           /* ошибка: нет переменной */
        "gaps 999\n"                    /* ошибка: вне диапазона */
        "bind $m+z resize grow left 12\n"
        "frobnicate\n"                  /* ошибка */
        "autostart files   # хвост\n";
    int n = wmc_parse(&c, user, strlen(user), &err);
    CHECK(n == 4 && err == 6);
    CHECK(c.gap == 6 && c.nauto == 2);
    b = wmc_match(&c, WMC_MOD_ALT, 'h'); CHECK(b && b->cmd == WMC_CMD_FOCUS && b->arg == 2);
    b = wmc_match(&c, WMC_MOD_ALT | WMC_MOD_SHIFT, 'X'); CHECK(b && b->cmd == WMC_CMD_KILL);
    b = wmc_match(&c, WMC_MOD_ALT, 'z'); CHECK(b && b->arg == 0 && b->arg2 == 12);

    /* CRLF и пустой ввод */
    wmc_conf_t d; wmc_defaults(&d);
    CHECK(wmc_parse(&d, "gaps 3\r\nborder 0\r\n", 17, &err) == 0 && d.gap == 3 && d.border == 0);
    CHECK(wmc_parse(&d, "", 0, &err) == 0);
}

int main(void) {
    test_split_h();
    test_split_v_wrap();
    test_close_collapse();
    test_resize_fullscreen_gaps();
    test_pool_limit();
    test_conf();
    printf(fails ? "wm_tile_test: %d FAILED\n" : "wm_tile_test: OK\n", fails);
    return fails != 0;
}
