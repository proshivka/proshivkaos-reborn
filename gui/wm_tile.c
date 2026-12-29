/* gui/wm_tile.c — реализация дерева тайлинга. См. wm_tile.h. */
#include "wm_tile.h"

#define NONE WMT_NONE

/* ---- пул и связный список детей ------------------------------------- */

static int alloc_node(wmt_tree_t *t, int kind) {
    for (int i = 0; i < WMT_MAX_NODES; i++) {
        wmt_node_t *n = &t->n[i];
        if (n->used) continue;
        n->used = 1;
        n->kind = (uint8_t)kind;
        n->parent = n->first = n->next = n->prev = NONE;
        n->win = NONE;
        n->weight = 1000;
        n->x = n->y = n->w = n->h = 0;
        return i;
    }
    return NONE;
}

static int free_count(const wmt_tree_t *t) {
    int c = 0;
    for (int i = 0; i < WMT_MAX_NODES; i++) if (!t->n[i].used) c++;
    return c;
}

static int child_count(const wmt_tree_t *t, int p) {
    int c = 0;
    for (int i = t->n[p].first; i != NONE; i = t->n[i].next) c++;
    return c;
}

/* Вставить `node` в список детей `parent` после `after` (NONE — в начало). */
static void link_after(wmt_tree_t *t, int parent, int after, int node) {
    wmt_node_t *n = &t->n[node];
    n->parent = (int16_t)parent;
    if (after == NONE) {
        n->prev = NONE;
        n->next = t->n[parent].first;
        if (n->next != NONE) t->n[n->next].prev = (int16_t)node;
        t->n[parent].first = (int16_t)node;
    } else {
        n->prev = (int16_t)after;
        n->next = t->n[after].next;
        if (n->next != NONE) t->n[n->next].prev = (int16_t)node;
        t->n[after].next = (int16_t)node;
    }
}

static void unlink_node(wmt_tree_t *t, int node) {
    wmt_node_t *n = &t->n[node];
    int p = n->parent;
    if (n->prev != NONE) t->n[n->prev].next = n->next;
    else if (p != NONE)  t->n[p].first = n->next;
    if (n->next != NONE) t->n[n->next].prev = n->prev;
    n->parent = n->prev = n->next = NONE;
}

/* Поставить `nw` на место `old` в родительском списке (nw ни к чему не привязан). */
static void replace_node(wmt_tree_t *t, int old, int nw) {
    wmt_node_t *o = &t->n[old], *w = &t->n[nw];
    w->parent = o->parent;
    w->prev = o->prev;
    w->next = o->next;
    if (o->prev != NONE) t->n[o->prev].next = (int16_t)nw;
    else if (o->parent != NONE) t->n[o->parent].first = (int16_t)nw;
    if (o->next != NONE) t->n[o->next].prev = (int16_t)nw;
    if (t->root == old) t->root = nw;
    o->parent = o->prev = o->next = NONE;
}

static int first_leaf(const wmt_tree_t *t, int n) {
    while (n != NONE && t->n[n].kind != WMT_LEAF) n = t->n[n].first;
    return n;
}

static int find_leaf(const wmt_tree_t *t, int win) {
    for (int i = 0; i < WMT_MAX_NODES; i++)
        if (t->n[i].used && t->n[i].kind == WMT_LEAF && t->n[i].win == win) return i;
    return NONE;
}

static void equalize_children(wmt_tree_t *t, int p) {
    for (int i = t->n[p].first; i != NONE; i = t->n[i].next) t->n[i].weight = 1000;
}

/* ---- публичный API --------------------------------------------------- */

void wmt_init(wmt_tree_t *t, int default_split) {
    for (int i = 0; i < WMT_MAX_NODES; i++) t->n[i].used = 0;
    t->root = t->focus = t->fullscreen = NONE;
    t->next_split = (default_split == WMT_SPLIT_V) ? WMT_SPLIT_V : WMT_SPLIT_H;
}

int wmt_has(const wmt_tree_t *t, int win) { return find_leaf(t, win) != NONE; }

int wmt_open(wmt_tree_t *t, int win) {
    if (win < 0 || find_leaf(t, win) != NONE) return -1;
    if (free_count(t) < 2) return -1;      /* лист + возможный новый контейнер */

    int leaf = alloc_node(t, WMT_LEAF);
    t->n[leaf].win = (int16_t)win;
    t->fullscreen = NONE;

    if (t->root == NONE) {
        t->root = t->focus = leaf;
        return 0;
    }

    int f = t->focus;
    if (f == NONE) f = first_leaf(t, t->root);
    int p = t->n[f].parent;

    /* Контейнер из единственного ребёнка просто меняет ориентацию. */
    if (p != NONE && child_count(t, p) == 1) t->n[p].kind = (uint8_t)t->next_split;

    if (p != NONE && t->n[p].kind == t->next_split) {
        /* Та же ориентация — новое окно делит место с сфокусированным. */
        if (t->n[f].weight < 16) equalize_children(t, p);
        int half = t->n[f].weight / 2;
        t->n[leaf].weight = (uint16_t)half;
        t->n[f].weight = (uint16_t)(t->n[f].weight - half);
        link_after(t, p, f, leaf);
    } else {
        /* Другая ориентация (или корень-лист) — заворачиваем лист в новый контейнер. */
        int s = alloc_node(t, t->next_split);
        t->n[s].weight = t->n[f].weight;
        replace_node(t, f, s);             /* обновит root, если f был корнем */
        link_after(t, s, NONE, f);
        link_after(t, s, f, leaf);
        t->n[f].weight = 1000;
        t->n[leaf].weight = 1000;
    }
    t->focus = leaf;
    return 0;
}

int wmt_close(wmt_tree_t *t, int win) {
    int leaf = find_leaf(t, win);
    if (leaf == NONE) return -1;

    int was_focus = (t->focus == leaf);
    if (t->fullscreen == leaf) t->fullscreen = NONE;

    int p = t->n[leaf].parent;
    int cand = (t->n[leaf].prev != NONE) ? t->n[leaf].prev : t->n[leaf].next;

    if (p == NONE) {                       /* последнее окно */
        t->n[leaf].used = 0;
        t->root = t->focus = NONE;
        return 0;
    }

    unlink_node(t, leaf);
    t->n[leaf].used = 0;

    if (child_count(t, p) == 1) {          /* схлопываем контейнер из одного ребёнка */
        int c = t->n[p].first;
        unlink_node(t, c);
        t->n[c].weight = t->n[p].weight;
        replace_node(t, p, c);
        t->n[p].used = 0;
    }

    if (was_focus) t->focus = first_leaf(t, cand);
    return 0;
}

void wmt_split(wmt_tree_t *t, int kind) {
    t->next_split = (kind == WMT_SPLIT_V) ? WMT_SPLIT_V : WMT_SPLIT_H;
}

int wmt_focus_win(wmt_tree_t *t, int win) {
    int l = find_leaf(t, win);
    if (l == NONE) return -1;
    t->focus = l;
    return 0;
}

int wmt_focused_win(const wmt_tree_t *t) {
    return (t->focus == NONE) ? -1 : t->n[t->focus].win;
}

void wmt_toggle_fullscreen(wmt_tree_t *t) {
    if (t->focus == NONE) return;
    t->fullscreen = (t->fullscreen == t->focus) ? NONE : t->focus;
}

/* ---- раскладка ------------------------------------------------------- */

static void layout_node(wmt_tree_t *t, int i, int x, int y, int w, int h, int gap) {
    wmt_node_t *n = &t->n[i];
    if (n->kind == WMT_LEAF) {
        n->x = x + gap;
        n->y = y + gap;
        n->w = w - 2 * gap;
        n->h = h - 2 * gap;
        if (n->w < 1) n->w = 1;
        if (n->h < 1) n->h = 1;
        return;
    }
    n->x = x; n->y = y; n->w = w; n->h = h;

    long sum = 0;
    for (int c = n->first; c != NONE; c = t->n[c].next) sum += t->n[c].weight;
    if (sum <= 0) sum = 1;

    int len = (n->kind == WMT_SPLIT_H) ? w : h;
    int pos = 0;
    for (int c = n->first; c != NONE; c = t->n[c].next) {
        int size = (t->n[c].next == NONE) ? len - pos
                                          : (int)((long long)len * t->n[c].weight / sum);
        if (n->kind == WMT_SPLIT_H) layout_node(t, c, x + pos, y, size, h, gap);
        else                        layout_node(t, c, x, y + pos, w, size, gap);
        pos += size;
    }
}

void wmt_layout(wmt_tree_t *t, int x, int y, int w, int h, int gap) {
    for (int i = 0; i < WMT_MAX_NODES; i++)
        if (t->n[i].used) t->n[i].x = t->n[i].y = t->n[i].w = t->n[i].h = 0;
    if (t->root == NONE) return;

    if (t->fullscreen != NONE && t->n[t->fullscreen].used) {
        wmt_node_t *f = &t->n[t->fullscreen];
        f->x = x; f->y = y; f->w = w; f->h = h;
        return;                            /* остальные листья остаются с w==0 */
    }
    layout_node(t, t->root, x, y, w, h, gap);
}

int wmt_rect(const wmt_tree_t *t, int win, int *x, int *y, int *w, int *h) {
    int l = find_leaf(t, win);
    if (l == NONE || t->n[l].w <= 0) return 0;
    if (x) *x = t->n[l].x;
    if (y) *y = t->n[l].y;
    if (w) *w = t->n[l].w;
    if (h) *h = t->n[l].h;
    return 1;
}

int wmt_at(const wmt_tree_t *t, int px, int py) {
    for (int i = 0; i < WMT_MAX_NODES; i++) {
        const wmt_node_t *n = &t->n[i];
        if (!n->used || n->kind != WMT_LEAF || n->w <= 0) continue;
        if (px >= n->x && px < n->x + n->w && py >= n->y && py < n->y + n->h)
            return n->win;
    }
    return -1;
}

/* ---- навигация по геометрии ----------------------------------------- */

static int overlap(int a0, int a1, int b0, int b1) {
    int lo = a0 > b0 ? a0 : b0;
    int hi = a1 < b1 ? a1 : b1;
    return hi - lo;
}

static int neighbour(const wmt_tree_t *t, int from, wmt_dir_t dir) {
    const wmt_node_t *f = &t->n[from];
    int best = NONE, bd = 0, bo = 0;
    for (int i = 0; i < WMT_MAX_NODES; i++) {
        const wmt_node_t *n = &t->n[i];
        if (!n->used || n->kind != WMT_LEAF || i == from || n->w <= 0) continue;
        int dist, ov;
        switch (dir) {
        case WMT_LEFT:
            dist = f->x - (n->x + n->w);
            ov = overlap(f->y, f->y + f->h, n->y, n->y + n->h); break;
        case WMT_RIGHT:
            dist = n->x - (f->x + f->w);
            ov = overlap(f->y, f->y + f->h, n->y, n->y + n->h); break;
        case WMT_UP:
            dist = f->y - (n->y + n->h);
            ov = overlap(f->x, f->x + f->w, n->x, n->x + n->w); break;
        default:
            dist = n->y - (f->y + f->h);
            ov = overlap(f->x, f->x + f->w, n->x, n->x + n->w); break;
        }
        if (dist < 0 || ov <= 0) continue;
        if (best == NONE || dist < bd || (dist == bd && ov > bo)) {
            best = i; bd = dist; bo = ov;
        }
    }
    return best;
}

int wmt_focus_dir(wmt_tree_t *t, wmt_dir_t dir) {
    if (t->focus == NONE) return -1;
    int n = neighbour(t, t->focus, dir);
    if (n == NONE) return -1;
    t->focus = n;
    return 0;
}

int wmt_move_dir(wmt_tree_t *t, wmt_dir_t dir) {
    if (t->focus == NONE || t->fullscreen != NONE) return -1;
    int n = neighbour(t, t->focus, dir);
    if (n == NONE) return -1;
    int16_t tmp = t->n[n].win;
    t->n[n].win = t->n[t->focus].win;
    t->n[t->focus].win = tmp;
    t->focus = n;                          /* фокус едет вместе с окном */
    return 0;
}

/* dir — сторона, которая сдвигается наружу при percent>0. Двигается граница
 * между сфокусированным узлом (или его предком) и соседом с этой стороны. */
int wmt_resize(wmt_tree_t *t, wmt_dir_t dir, int percent) {
    if (t->focus == NONE || percent == 0) return -1;
    int want = (dir == WMT_LEFT || dir == WMT_RIGHT) ? WMT_SPLIT_H : WMT_SPLIT_V;
    int fwd = (dir == WMT_RIGHT || dir == WMT_DOWN);

    int c = t->focus;
    while (t->n[c].parent != NONE && t->n[t->n[c].parent].kind != want)
        c = t->n[c].parent;
    int p = t->n[c].parent;
    if (p == NONE) return -1;
    int o = fwd ? t->n[c].next : t->n[c].prev;
    if (o == NONE) return -1;

    long sum = 0;
    for (int i = t->n[p].first; i != NONE; i = t->n[i].next) sum += t->n[i].weight;
    int min = (int)(sum / 20);             /* не меньше 5% */
    int d = (int)(sum * percent / 100);
    if (d > 0 && d > t->n[o].weight - min) d = t->n[o].weight - min;
    if (d < 0 && -d > t->n[c].weight - min) d = -(t->n[c].weight - min);
    if (d == 0) return -1;

    t->n[c].weight = (uint16_t)(t->n[c].weight + d);
    t->n[o].weight = (uint16_t)(t->n[o].weight - d);
    return 0;
}
