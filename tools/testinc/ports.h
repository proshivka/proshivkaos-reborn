/* Заглушка arch/x86/ports.h для хост-тестов: inb/outb определяет сам тест. */
#ifndef TESTINC_PORTS_H
#define TESTINC_PORTS_H
#include <stdint.h>
uint8_t inb(uint16_t port);
void outb(uint16_t port, uint8_t v);
#endif
