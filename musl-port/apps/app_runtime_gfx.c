/* apps/app_runtime_gfx.c — привязка графического и input-бэкендов
 * (hal_gfx_*, hal_input_*) для профилей gui и touch.
 */
#include "app_registry.h"
#include "hal_gfx.h"
#include "hal_input.h"

static int rt_gfx_available(void) {
    return hal_gfx_width() > 0 && hal_gfx_height() > 0;
}

static int rt_input_poll(pos_input_event_t *ev) {
    if (!ev) return 0;
    hal_input_event_t hev;
    if (!hal_input_poll(&hev)) return 0;
    ev->type    = hev.type;
    ev->x       = hev.x;
    ev->y       = hev.y;
    ev->pressed = hev.pressed;
    ev->key     = hev.key;
    return 1;
}

void app_backend_gfx_init(void) {
    static const pos_gfx_ops_t ops = {
        .gfx_available   = rt_gfx_available,
        .gfx_width       = hal_gfx_width,
        .gfx_height      = hal_gfx_height,
        .gfx_clear       = hal_gfx_clear,
        .gfx_put_pixel   = hal_gfx_put_pixel,
        .gfx_fill_rect   = hal_gfx_fill_rect,
        .gfx_draw_rect   = hal_gfx_draw_rect,
        .gfx_draw_string = hal_gfx_draw_string,
        .gfx_present     = hal_gfx_present,
        .input_poll      = rt_input_poll
    };
    app_runtime_set_gfx(&ops);
}
