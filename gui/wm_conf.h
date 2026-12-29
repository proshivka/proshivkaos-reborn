/* gui/wm_conf.h — конфиг тайлингового WM (/etc/wm.conf), синтаксис в стиле i3.
 * Формат описан в docs/WM_TILING.md. Парсер не зависит от libc и ядра:
 * на вход — буфер с текстом (его читает wm.c через ramfs_read()).
 */
#ifndef PROSHIVKAOS_WM_CONF_H
#define PROSHIVKAOS_WM_CONF_H

#include <stddef.h>
#include <stdint.h>

#define WMC_MAX_BINDS 64
#define WMC_MAX_VARS  8
#define WMC_MAX_AUTO  4
#define WMC_STR       32

#define WMC_MOD_ALT   1u
#define WMC_MOD_SHIFT 2u

/* Коды клавиш: ASCII для обычных (буквы — строчные) и те же значения, что
 * HAL_KEY_* из hal/hal.h, для стрелок (в wm.c проверить _Static_assert'ом). */
#define WMC_KEY_UP    0x100
#define WMC_KEY_DOWN  0x101
#define WMC_KEY_LEFT  0x102
#define WMC_KEY_RIGHT 0x103

typedef enum {
    WMC_CMD_NONE = 0,
    WMC_CMD_EXEC,          /* str = имя приложения */
    WMC_CMD_FOCUS,         /* arg = направление 0..3 (wmt_dir_t) */
    WMC_CMD_MOVE,          /* arg = направление */
    WMC_CMD_SPLIT,         /* arg = 1 (h) или 2 (v) — как wmt_kind_t */
    WMC_CMD_RESIZE,        /* arg = направление, arg2 = проценты со знаком */
    WMC_CMD_KILL,
    WMC_CMD_FULLSCREEN,
    WMC_CMD_RELOAD,
    WMC_CMD_FLOAT,         /* плавающие окна <-> тайлинг */
    WMC_CMD_MENU           /* открыть/закрыть меню приложений («Пуск») */
} wmc_cmd_t;

typedef struct {
    uint8_t mods;          /* WMC_MOD_* */
    int     key;
    uint8_t cmd;           /* wmc_cmd_t */
    int     arg, arg2;
    char    str[WMC_STR];
} wmc_bind_t;

typedef struct { char name[16]; char value[24]; } wmc_var_t;

typedef struct {
    int gap;               /* отступ вокруг окна, пикс. */
    int border;            /* толщина рамки, пикс. (0 — без рамки) */
    int default_split;     /* 1 = h, 2 = v */
    int nbinds;
    wmc_bind_t binds[WMC_MAX_BINDS];
    int nauto;
    char autostart[WMC_MAX_AUTO][WMC_STR];
    int nvars;
    wmc_var_t vars[WMC_MAX_VARS];
} wmc_conf_t;

/* Встроенные значения по умолчанию (те же, что configs/wm.conf). */
void wmc_defaults(wmc_conf_t *c);

/* Разбор текста. Плохие строки пропускаются. Возвращает число ошибок;
 * *first_err_line (если не NULL) — номер первой плохой строки (с 1) или 0. */
int wmc_parse(wmc_conf_t *c, const char *text, size_t len, int *first_err_line);

/* Найти привязку для нажатия. `mods` — состояние Alt/Shift, `key` — то, что вернул
 * keyboard_poll() (заглавные буквы приводятся к строчным, а Shift у не-букв
 * игнорируется: у символов пишется результирующий символ без Shift). */
const wmc_bind_t *wmc_match(const wmc_conf_t *c, uint8_t mods, int key);

#endif
