/* arch/x86_64/hal_gfx_x86_64.c — графический HAL для x86_64 через UEFI GOP (Limine). */
#include <stddef.h>
#include "hal_gfx.h"
#include "gfxfb.h"
#include "palette.h"
#include "limine.h"

struct limine_framebuffer *x86_64_get_framebuffer(void);

static int g_gfx_ready = 0;

static void clear_physical_fb(struct limine_framebuffer *fb) {
    volatile uint8_t *base = (volatile uint8_t *)fb->address;
    for (uint64_t y = 0; y < fb->height; y++) {
        volatile uint32_t *line = (volatile uint32_t *)(base + y * fb->pitch);
        for (uint64_t x = 0; x < fb->width; x++)
            line[x] = 0;
    }
}

void hal_gfx_init(void) {
    palette_init();

    struct limine_framebuffer *fb = x86_64_get_framebuffer();
    if (!fb || !fb->address || fb->bpp != 32) {
        g_gfx_ready = 0;
        return;
    }

    int w = (int)fb->width;
    int h = (int)fb->height;
    if ((long)w * (long)h > GFXFB_MAX_PIXELS) {
        w = 1920;
        h = 1080;
        if (w > (int)fb->width) w = (int)fb->width;
        if (h > (int)fb->height) h = (int)fb->height;
    }

    clear_physical_fb(fb);
    gfxfb_bind(fb->address, w, h, (int)fb->pitch, GFXFB_FMT_XRGB32);
    g_gfx_ready = 1;
}

int hal_gfx_set_resolution(int width, int height) {
    struct limine_framebuffer *fb = x86_64_get_framebuffer();
    if (!fb || !fb->address || fb->bpp != 32)
        return 0;

    if (width <= 0 || height <= 0)
        return 0;
    if (width > (int)fb->width || height > (int)fb->height)
        return 0;
    if ((long)width * (long)height > GFXFB_MAX_PIXELS)
        return 0;

    clear_physical_fb(fb);
    gfxfb_bind(fb->address, width, height, (int)fb->pitch, GFXFB_FMT_XRGB32);
    g_gfx_ready = 1;
    return 1;
}

int hal_gfx_is_vbe(void) {
    /* Для UI это означает «не mode 13h, доступно высокое разрешение». */
    return g_gfx_ready;
}

void hal_gfx_set_image_palette(const uint8_t *rgb_255, int count, int start_index) {
    palette_set_range(rgb_255, count, start_index);
}
