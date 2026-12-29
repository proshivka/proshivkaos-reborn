/* tools/keyboard_layout_test.c — хост-тест переключения раскладки в arch/x86/keyboard.c.
 * keyboard.c копируется во временный каталог, чтобы вместо настоящего ports.h (inb/outb
 * через ассемблер) подтянулась заглушка из tools/testinc: см. цель test-kbd в Makefile.
 */
#include <stdio.h>
#include <stdint.h>
#include "hal.h"

static uint8_t q[64]; static int qh, qt;
uint8_t inb(uint16_t port) {
    if (port == 0x64) return qh != qt ? 1 : 0;      /* бит «буфер полон» */
    if (port == 0x60) return q[qh++ % 64];
    return 0;
}
void outb(uint16_t port, uint8_t v) { (void)port; (void)v; }

int keyboard_poll(void);
int keyboard_get_layout(void);
int keyboard_translate_layout(int c);
void keyboard_toggle_layout(void);

static int fails;
#define CHECK(c) do { if (!(c)) { printf("FAIL %d: %s\n", __LINE__, #c); fails++; } } while (0)

static int feed(int sc) { q[qt++ % 64] = (uint8_t)sc; return keyboard_poll(); }

int main(void) {
    int r;
    /* Alt, затем Shift -> русская раскладка */
    feed(0x38); feed(0x2A); CHECK(keyboard_get_layout() == 1);
    feed(0xAA); feed(0xB8);                         /* отпускание Shift и Alt */
    r = feed(0x23);                                 /* физическая клавиша H -> «р» */
    CHECK(r == 0x0440);
    /* Shift, затем Alt -> обратно в английскую */
    feed(0x2A); feed(0x38); CHECK(keyboard_get_layout() == 0);
    feed(0xB8); feed(0xAA);
    r = feed(0x23); CHECK(r == 'h');
    /* Ctrl+Shift в обоих порядках */
    feed(0x1D); feed(0x2A); CHECK(keyboard_get_layout() == 1);
    feed(0x9D); feed(0xAA);
    feed(0x2A); feed(0x1D); CHECK(keyboard_get_layout() == 0);
    feed(0xAA); feed(0x9D);
    /* Alt+буква всегда латиница, даже в русской раскладке */
    feed(0x38); feed(0x2A); feed(0xAA);             /* Alt зажат, раскладка RU */
    CHECK(keyboard_get_layout() == 1);
    r = feed(0x23); CHECK(r == 'h');                /* Alt+H -> 'h' */
    feed(0xB8);
    r = feed(0x23); CHECK(r == 0x0440);
    /* перевод символов USB-клавиатуры */
    CHECK(keyboard_translate_layout('h') == 0x0440);
    CHECK(keyboard_translate_layout('H') == 0x0420);
    CHECK(keyboard_translate_layout('\n') == '\n');
    CHECK(keyboard_translate_layout(0x0440) == 0x0440);
    keyboard_toggle_layout();
    CHECK(keyboard_translate_layout('h') == 'h');
    printf(fails ? "keyboard_layout_test: %d FAILED\n" : "keyboard_layout_test: OK\n", fails);
    return fails != 0;
}
