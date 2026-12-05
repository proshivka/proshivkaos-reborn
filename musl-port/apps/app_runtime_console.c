/* apps/app_runtime_console.c — привязка консольного бэкенда (hal_console_*)
 * для текстового профиля (TEXT_SOURCES).
 */
#include "app_registry.h"
#include "hal.h"

void app_backend_console_init(void) {
    static const pos_console_ops_t ops = {
        .print         = hal_console_write,
        .putc          = hal_console_putc,
        .getc          = hal_console_getc,
        .getc_blocking = hal_console_getc_blocking,
        .clear         = hal_console_clear,
        .goto_xy       = hal_console_goto,
        .set_color     = hal_console_set_color,
        .reset_color   = hal_console_reset_color
    };
    app_runtime_set_console(&ops);
}
