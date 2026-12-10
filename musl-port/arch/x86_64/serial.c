/* arch/x86_64/serial.c — минимальный драйвер COM1 (0x3F8) для отладки и shell. */
#include <stdint.h>
#include "ports.h"

#define COM1 0x3F8

static int g_serial_ready = 0;

void serial_init(void) {
    outb(COM1 + 1, 0x00); /* отключить прерывания */
    outb(COM1 + 3, 0x80); /* DLAB = 1 */
    outb(COM1 + 0, 0x01); /* делитель 1 -> 115200 бод (младший байт) */
    outb(COM1 + 1, 0x00); /* старший байт */
    outb(COM1 + 3, 0x03); /* 8 бит, без чётности, 1 стоп-бит */
    outb(COM1 + 2, 0xC7); /* FIFO вкл, очистить, порог 14 байт */

    /* На реальном ПК COM1 может не быть вовсе. Тогда чтение порта отдаёт
     * 0xFF (шина "в воздухе"): бит "данные готовы" выглядит взведённым, и
     * serial_getc() без этой проверки бесконечно сыпал бы байты 0xFF в shell.
     * Поэтому порт считаем рабочим, только если UART проходит loopback-тест. */
    if (inb(COM1 + 5) == 0xFF) {            /* LSR == 0xFF — устройства нет */
        g_serial_ready = 0;
        return;
    }
    outb(COM1 + 4, 0x1E);                   /* режим loopback */
    outb(COM1 + 0, 0xAE);
    if (inb(COM1 + 0) != 0xAE) {            /* эхо не вернулось — это не UART */
        g_serial_ready = 0;
        return;
    }
    outb(COM1 + 4, 0x0B); /* обычный режим: IRQ enable, RTS/DSR set */
    g_serial_ready = 1;
}

void serial_putc(char c) {
    if (!g_serial_ready) return;
    if (c == '\n') {
        while ((inb(COM1 + 5) & 0x20) == 0) { }
        outb(COM1, '\r');
    }
    while ((inb(COM1 + 5) & 0x20) == 0) { }
    outb(COM1, (uint8_t)c);
}

void serial_write(const char *s) {
    while (*s) serial_putc(*s++);
}

int serial_getc(void) {
    if (!g_serial_ready) return -1;
    uint8_t lsr = inb(COM1 + 5);
    if (lsr == 0xFF || (lsr & 0x01) == 0) return -1;
    uint8_t c = inb(COM1);
    if (c == '\r') c = '\n';
    return (int)c;
}
