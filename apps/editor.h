/* apps/editor.h — полноэкранный адаптивный текстовый редактор (text, gui, touch).
 * Бинды в стиле micro: Ctrl+S сохранить, Ctrl+Q выйти, Ctrl+F найти.
 * Поддерживает автодополнение скобок и кавычек (), [], {}, "", ''.
 */
#ifndef PROSHIVKAOS_EDITOR_H
#define PROSHIVKAOS_EDITOR_H

#include <stdint.h>

typedef struct {
    void (*get_size)(void *ctx, int *rows, int *cols);
    void (*begin_frame)(void *ctx);
    void (*goto_xy)(void *ctx, int row, int col);
    void (*set_color)(void *ctx, uint8_t fg, uint8_t bg);
    void (*reset_color)(void *ctx);
    void (*putc)(void *ctx, char c);
    void (*end_frame)(void *ctx, int cur_r, int cur_c);
    void *ctx;
} editor_io_t;

/* Блокирующий запуск для текстового shell. */
void editor_run(const char *path);

/* Событийный API для графических режимов (gui и touch). */
void editor_open(const char *path);
/* Обработать одну клавишу. Возвращает 1 — продолжаем, 0 — выход (Ctrl+Q). */
int  editor_handle_key(int key);
void editor_render(const editor_io_t *io);

#endif
