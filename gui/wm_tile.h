/* gui/wm_tile.h — дерево тайлинга в стиле i3 (ручной splith/splitv).
 *
 * Чистая логика без зависимостей от hal/gfx/arch: фиксированный пул узлов,
 * никакого malloc. Поэтому собирается и тестируется на хосте
 * (tools/wm_tile_test.c), а в ядре используется из gui/wm.c.
 *
 * Модель:
 *   - лист (WMT_LEAF) — одно окно, `win` — id приложения в wm.c;
 *   - контейнер WMT_SPLIT_H — дети слева направо, WMT_SPLIT_V — сверху вниз;
 *   - размер ребёнка = его weight / сумма weight братьев;
 *   - `split h|v` задаёт ориентацию для СЛЕДУЮЩЕГО открытого окна (как в i3).
 */
#ifndef PROSHIVKAOS_WM_TILE_H
#define PROSHIVKAOS_WM_TILE_H

#include <stdint.h>

#define WMT_MAX_NODES 32      /* окон не больше ~16: контейнеры тоже занимают узлы */
#define WMT_NONE      (-1)

typedef enum { WMT_LEAF = 0, WMT_SPLIT_H = 1, WMT_SPLIT_V = 2 } wmt_kind_t;
typedef enum { WMT_LEFT = 0, WMT_RIGHT, WMT_UP, WMT_DOWN } wmt_dir_t;

typedef struct {
    uint8_t  used;
    uint8_t  kind;                       /* wmt_kind_t */
    int16_t  parent, first, next, prev;  /* индексы в пуле или WMT_NONE */
    int16_t  win;                        /* только лист */
    uint16_t weight;                     /* доля в родителе */
    int      x, y, w, h;                 /* заполняется wmt_layout(); w==0 — не виден */
} wmt_node_t;

typedef struct {
    wmt_node_t n[WMT_MAX_NODES];
    int root;          /* индекс корня или WMT_NONE */
    int focus;         /* индекс листа в фокусе или WMT_NONE */
    int next_split;    /* WMT_SPLIT_H / WMT_SPLIT_V — для следующего wmt_open */
    int fullscreen;    /* индекс листа на весь экран или WMT_NONE */
} wmt_tree_t;

void wmt_init(wmt_tree_t *t, int default_split);

/* Окна. Возвращают 0 или -1 (нет места в пуле / окно уже есть / нет такого). */
int  wmt_open(wmt_tree_t *t, int win);   /* новое окно получает фокус */
int  wmt_close(wmt_tree_t *t, int win);  /* схлопывает контейнеры из одного ребёнка */
int  wmt_has(const wmt_tree_t *t, int win);

/* Команды из конфига */
void wmt_split(wmt_tree_t *t, int kind);                 /* split h | split v */
int  wmt_focus_dir(wmt_tree_t *t, wmt_dir_t dir);        /* по геометрии, нужен wmt_layout() */
int  wmt_move_dir(wmt_tree_t *t, wmt_dir_t dir);         /* меняет окна местами */
int  wmt_resize(wmt_tree_t *t, wmt_dir_t dir, int percent); /* percent<0 — уменьшить */
void wmt_toggle_fullscreen(wmt_tree_t *t);
int  wmt_focus_win(wmt_tree_t *t, int win);              /* клик мышью по окну */
int  wmt_focused_win(const wmt_tree_t *t);               /* id окна или -1 */

/* Раскладка по прямоугольнику рабочей области. `gap` — отступ вокруг каждого
 * окна (между двумя окнами получается 2*gap). */
void wmt_layout(wmt_tree_t *t, int x, int y, int w, int h, int gap);
int  wmt_rect(const wmt_tree_t *t, int win, int *x, int *y, int *w, int *h); /* 1 — виден */
int  wmt_at(const wmt_tree_t *t, int px, int py);        /* id окна под точкой или -1 */

#endif
