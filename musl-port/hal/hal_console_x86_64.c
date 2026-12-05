/* hal/hal_console_x86_64.c — консоль для текстового профиля x86_64 (UEFI/Limine).
 *
 * На современном ПК без Legacy BIOS нет текстового режима VGA 0xB8000,
 * поэтому вывод дублируется в:
 *   1) последовательный порт COM1 (для отладки / -serial stdio);
 *   2) графический фреймбуфер UEFI GOP (шрифтом 8x16 из arch/x86/font8x16_data.c).
 * Ввод принимается как с PS/2-клавиатуры, так и с COM1.
 */
#include <stdint.h>
#include <stddef.h>
#include "hal.h"
#include "limine.h"
#include "font8x16.h"

void serial_putc(char c);
void serial_write(const char *s);
int  serial_getc(void);
int  keyboard_poll(void);
int  usb_hid_kbd_poll(void);
struct limine_framebuffer *x86_64_get_framebuffer(void);

static void (*g_capture_fn)(char c, void *ctx) = 0;
static void *g_capture_ctx = 0;

/* ---- Графическая текстовая консоль поверх UEFI GOP --------------------- */
static volatile uint8_t *g_fb = NULL;
static uint32_t g_fb_w = 0, g_fb_h = 0, g_fb_pitch = 0;
static int g_scale = 1;
static int g_cols = 80, g_rows = 25;
static int g_cur_col = 0, g_cur_row = 0;
static uint8_t g_fg = HAL_COLOR_LIGHT_GREY;
static uint8_t g_bg = HAL_COLOR_BLACK;

/* Стандартная 16-цветная палитра VGA в формате 0x00RRGGBB */
static const uint32_t vga16_rgb[16] = {
    0x000000, 0x0000AA, 0x00AA00, 0x00AAAA,
    0xAA0000, 0xAA00AA, 0xAA5500, 0xAAAAAA,
    0x555555, 0x5555FF, 0x55FF55, 0x55FFFF,
    0xFF5555, 0xFF55FF, 0xFFFF55, 0xFFFFFF
};

/* Декодер UTF-8 -> Unicode codepoint -> слот шрифта */
static uint32_t utf8_cp = 0;
static uint8_t  utf8_rem = 0;

static uint8_t cp_to_slot(uint32_t cp) {
    if (cp < 0x80) return (uint8_t)cp;
    for (unsigned i = 0; i < g_vga_glyph_map_len; i++) {
        if (g_vga_glyph_map[i].cp == cp)
            return g_vga_glyph_map[i].slot;
    }
    return '?';
}

static void fb_draw_glyph(int col, int row, uint8_t slot, uint32_t fg, uint32_t bg) {
    if (!g_fb) return;
    int s = g_scale;
    int px = col * 8 * s;
    int py = row * 16 * s;
    const uint8_t *glyph = g_vga_font[slot];

    for (int y = 0; y < 16; y++) {
        uint8_t bits = glyph[y];
        for (int sy = 0; sy < s; sy++) {
            volatile uint32_t *line = (volatile uint32_t *)(g_fb + (size_t)(py + y * s + sy) * g_fb_pitch) + px;
            for (int x = 0; x < 8; x++) {
                uint32_t c = (bits & (0x80 >> x)) ? fg : bg;
                for (int sx = 0; sx < s; sx++)
                    line[x * s + sx] = c;
            }
        }
    }
}

static void fb_clear_all(void) {
    if (!g_fb) return;
    uint32_t bg = vga16_rgb[g_bg & 0x0F];
    for (uint32_t y = 0; y < g_fb_h; y++) {
        volatile uint32_t *line = (volatile uint32_t *)(g_fb + (size_t)y * g_fb_pitch);
        for (uint32_t x = 0; x < g_fb_w; x++)
            line[x] = bg;
    }
    g_cur_col = 0;
    g_cur_row = 0;
}

static void fb_scroll(void) {
    if (!g_fb || g_rows <= 1) return;
    uint32_t row_bytes = g_fb_pitch;
    int step = 16 * g_scale;
    int text_h = g_rows * step;
    for (int y = 0; y < text_h - step; y++) {
        volatile uint32_t *dst = (volatile uint32_t *)(g_fb + (size_t)y * row_bytes);
        volatile uint32_t *src = (volatile uint32_t *)(g_fb + (size_t)(y + step) * row_bytes);
        for (uint32_t x = 0; x < g_fb_w; x++)
            dst[x] = src[x];
    }
    uint32_t bg = vga16_rgb[g_bg & 0x0F];
    for (int y = text_h - step; y < text_h; y++) {
        volatile uint32_t *dst = (volatile uint32_t *)(g_fb + (size_t)y * row_bytes);
        for (uint32_t x = 0; x < g_fb_w; x++)
            dst[x] = bg;
    }
    g_cur_row = g_rows - 1;
}

static void fb_emit_cp(uint32_t cp) {
    if (!g_fb) return;
    if (cp == '\r') { g_cur_col = 0; return; }
    if (cp == '\n') {
        g_cur_col = 0;
        g_cur_row++;
        if (g_cur_row >= g_rows) fb_scroll();
        return;
    }
    if (cp == '\b') {
        if (g_cur_col > 0) {
            g_cur_col--;
            fb_draw_glyph(g_cur_col, g_cur_row, ' ',
                          vga16_rgb[g_fg & 0x0F], vga16_rgb[g_bg & 0x0F]);
        }
        return;
    }
    if (cp == '\t') {
        int next = (g_cur_col + 4) & ~3;
        while (g_cur_col < next) fb_emit_cp(' ');
        return;
    }

    fb_draw_glyph(g_cur_col, g_cur_row, cp_to_slot(cp),
                  vga16_rgb[g_fg & 0x0F], vga16_rgb[g_bg & 0x0F]);
    g_cur_col++;
    if (g_cur_col >= g_cols) {
        g_cur_col = 0;
        g_cur_row++;
        if (g_cur_row >= g_rows) fb_scroll();
    }
}

static void fb_putc_utf8(char c) {
    uint8_t b = (uint8_t)c;
    if (utf8_rem == 0) {
        if (b < 0x80) {
            fb_emit_cp(b);
        } else if ((b & 0xE0) == 0xC0) {
            utf8_cp = b & 0x1F;
            utf8_rem = 1;
        } else if ((b & 0xF0) == 0xE0) {
            utf8_cp = b & 0x0F;
            utf8_rem = 2;
        } else if ((b & 0xF8) == 0xF0) {
            utf8_cp = b & 0x07;
            utf8_rem = 3;
        }
    } else if ((b & 0xC0) == 0x80) {
        utf8_cp = (utf8_cp << 6) | (b & 0x3F);
        if (--utf8_rem == 0)
            fb_emit_cp(utf8_cp);
    } else {
        utf8_rem = 0;
    }
}

/* ---- Публичный HAL API ------------------------------------------------- */
void hal_console_set_capture(void (*fn)(char c, void *ctx), void *ctx) {
    g_capture_fn = fn;
    g_capture_ctx = ctx;
}

void hal_console_init(void) {
    struct limine_framebuffer *fb = x86_64_get_framebuffer();
    if (fb && fb->address && fb->bpp == 32) {
        g_fb       = (volatile uint8_t *)fb->address;
        g_fb_w     = (uint32_t)fb->width;
        g_fb_h     = (uint32_t)fb->height;
        g_fb_pitch = (uint32_t)fb->pitch;
        int s      = (int)(g_fb_w / 640);
        if (s < 1) s = 1;
        if (s > 4) s = 4;
        g_scale    = s;
        g_cols     = (int)(g_fb_w / (8 * g_scale));
        g_rows     = (int)(g_fb_h / (16 * g_scale));
        if (g_cols < 1) g_cols = 1;
        if (g_rows < 1) g_rows = 1;
        fb_clear_all();
    }
}

void hal_console_putc(char c) {
    if (g_capture_fn) { g_capture_fn(c, g_capture_ctx); return; }
    serial_putc(c);
    fb_putc_utf8(c);
}

void hal_console_write(const char *s) {
    if (g_capture_fn) {
        while (*s) g_capture_fn(*s++, g_capture_ctx);
        return;
    }
    while (*s) hal_console_putc(*s++);
}

int hal_console_getc(void) {
    int c = keyboard_poll();
    if (c >= 0) return c;
    c = usb_hid_kbd_poll();
    if (c >= 0) return c;
    return serial_getc();
}

char hal_console_getc_blocking(void) {
    for (;;) {
        int c = hal_console_getc();
        if (c >= 0 && c <= 0xFF) return (char)c;
    }
}

void hal_console_set_color(uint8_t fg, uint8_t bg) {
    g_fg = fg & 0x0F;
    g_bg = bg & 0x0F;
}

void hal_console_reset_color(void) {
    g_fg = HAL_COLOR_LIGHT_GREY;
    g_bg = HAL_COLOR_BLACK;
}

void hal_console_clear(void) {
    serial_write("\x1b[2J\x1b[H");
    fb_clear_all();
}

void hal_console_goto(int row, int col) {
    if (row < 0) row = 0;
    if (col < 0) col = 0;
    if (row >= g_rows) row = g_rows - 1;
    if (col >= g_cols) col = g_cols - 1;
    g_cur_row = row;
    g_cur_col = col;
}

void hal_console_get_size(int *rows, int *cols) {
    if (rows) *rows = g_rows > 0 ? g_rows : 25;
    if (cols) *cols = g_cols > 0 ? g_cols : 80;
}
