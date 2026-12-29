/* gui/gconsole.h — текстовая консоль поверх пиксельного окна.
 * Хранит текст как ЛОГИЧЕСКИЕ строки (как реальный терминал/скроллбек),
 * а не как фиксированную сетку "столбцы x строки" — перенос по словам/
 * символам пересчитывается заново при каждой отрисовке, исходя из
 * ТЕКУЩЕГО размера окна. Поэтому ресайз окна меняет разбивку на строки
 * "живьём", как в реальном терминале (iTerm/Windows Terminal/gnome-terminal).
 */
#ifndef GUI_GCONSOLE_H
#define GUI_GCONSOLE_H

#include "hal_gfx.h"
#include "window.h"

#define GC_MAX_LINES    64
#define GC_MAX_LINE_LEN 120

/* Размер теневой сетки — того, что уже нарисовано на экране. На
 * телефоне при масштабе три это около сорока на сорок клеток; с запасом
 * на мелкий шрифт и большие окна. Если сетка больше, консоль просто
 * рисуется целиком, как раньше. */
#define GC_SHADOW_ROWS  128
#define GC_SHADOW_COLS  160

typedef struct {
    const gui_window_t *win;      /* может быть 0, если задан явный rect */

    /* Явная область вывода вместо окна. Нужна тач-сборке: там приложения
     * занимают весь экран и никакого gui_window_t с заголовком и рамкой
     * у них нет — есть просто прямоугольник, выделенный оболочкой. */
    int use_rect;
    int rect_x, rect_y, rect_w, rect_h;

    /* Масштаб шрифта. 0 — автоподбор под разрешение экрана,
     * 1 — как на десктопе 320x200, 2-4 — для высоких разрешений и телефона. */
    int scale;

    /* Клетка хранит КОД СИМВОЛА Юникода (BMP), а не байт: кириллица в
     * UTF-8 — два байта на букву, и клетка на экране — одна буква.
     * Байты, приходящие через gconsole_putc(), собираются в символы тут же,
     * недособранный остаток лежит в u8_cp/u8_left. */
    uint16_t lines[GC_MAX_LINES][GC_MAX_LINE_LEN];
    uint8_t color[GC_MAX_LINES][GC_MAX_LINE_LEN];   /* цвет каждого символа отдельно */
    int  line_len[GC_MAX_LINES];
    int  line_count;
    uint32_t u8_cp;     /* символ, собранный из уже пришедших байтов */
    int      u8_left;   /* сколько продолжающих байтов ещё ждём      */
    uint8_t fg, bg;
    uint8_t ink;   /* цвет, которым пишутся СЛЕДУЮЩИЕ символы — см. gconsole_set_ink() */

    /* ЧТО УЖЕ НАРИСОВАНО.
     *
     * Раньше консоль при каждой отрисовке заливала свою область и
     * рисовала заново ВСЕ символы. На телефоне это полэкрана на каждое
     * нажатие клавиши — и при быстром наборе интерфейс не успевал
     * между нажатиями.
     *
     * Теперь помнится, какой символ и каким цветом стоит в каждой
     * клетке, и рисуются только расхождения. Правильность при этом
     * получается сама: если текст прокрутился, расходятся все клетки,
     * и перерисовывается всё. А набор одной буквы — одна клетка. */
    uint16_t shadow_ch[GC_SHADOW_ROWS][GC_SHADOW_COLS];
    uint8_t shadow_fg[GC_SHADOW_ROWS][GC_SHADOW_COLS];
    int     shadow_valid;
    int     shadow_x, shadow_y, shadow_cols, shadow_rows, shadow_scale;
    uint8_t shadow_bg;

    void (*capture)(char c, void *ctx);
    void *capture_ctx;
} gconsole_t;

void gconsole_init(gconsole_t *gc, const gui_window_t *win, uint8_t fg, uint8_t bg);
void gconsole_clear(gconsole_t *gc);

/* Экран под консолью изменил кто-то другой: следующая отрисовка будет
 * полной. Нужна при возврате в приложение с другого экрана. */
void gconsole_invalidate(gconsole_t *gc);
int  gconsole_is_valid(const gconsole_t *gc);
/* Байт потока UTF-8: многобайтные символы собираются из нескольких вызовов.
 * ASCII (в том числе '\n' и '\b') работает как раньше. */
void gconsole_putc(gconsole_t *gc, char c);
/* Сразу символ по коду Юникода (то, что отдаёт экранная клавиатура). */
void gconsole_putcp(gconsole_t *gc, uint32_t cp);
void gconsole_write(gconsole_t *gc, const char *s);
int  gconsole_dirty_span(gconsole_t *gc, int *top_y, int *bottom_y);   /* см. gconsole.c */
void gconsole_set_valid(gconsole_t *gc, int valid);
void gconsole_render(gconsole_t *gc);   /* пересчитывает перенос строк и рисует */

void gconsole_set_colors(gconsole_t *gc, uint8_t fg, uint8_t bg);

/* Рисовать не в окно, а в заданный прямоугольник. */
void gconsole_set_rect(gconsole_t *gc, int x, int y, int w, int h);

/* Масштаб шрифта (0 — автоподбор под разрешение, 1 — десктоп, 2-4 — телефон/HiDPI). */
void gconsole_set_scale(gconsole_t *gc, int scale);

/* Сколько символов помещается в строку и сколько строк при текущих размерах и масштабе —
 * приложениям нужно знать это, чтобы форматировать вывод. */
int  gconsole_cols(const gconsole_t *gc);
int  gconsole_rows(const gconsole_t *gc);

/* Цвет для следующих символов, которые будут записаны через putc/write —
 * не трогает уже написанный текст. Сбросить к цвету по умолчанию:
 * gconsole_set_ink(gc, gc->fg). */
void gconsole_set_ink(gconsole_t *gc, uint8_t color);

/* Перенаправление вывода консоли в буфер/обработчик (NULL — обычный вывод). */
void gconsole_set_capture(gconsole_t *gc, void (*fn)(char c, void *ctx), void *ctx);

#endif
