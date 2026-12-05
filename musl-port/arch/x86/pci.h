/* arch/x86/pci.h — минимальный доступ к PCI config space (механизм #1,
 * порты 0xCF8/0xCFC) — нужен только для одной вещи: найти линейный
 * framebuffer видеокарты (BAR0) для режимов выше 320x200 (см. vbe.c).
 */
#ifndef ARCH_X86_PCI_H
#define ARCH_X86_PCI_H

#include <stdint.h>

/* Ищет первое PCI-устройство класса "Display controller" (0x03).
 * Возвращает 1 и заполняет bus/dev/func при успехе, иначе 0. */
int pci_find_vga(uint8_t *out_bus, uint8_t *out_dev, uint8_t *out_func);

/* Читает BAR0 устройства и возвращает физический адрес (маскирует флаги). */
uint32_t pci_read_bar0(uint8_t bus, uint8_t dev, uint8_t func);

/* Сырой доступ к config space и поиск устройства по vendor/device ID / классу. */
uint32_t pci_config_read32(uint8_t bus, uint8_t dev, uint8_t func, uint8_t offset);
void     pci_config_write32(uint8_t bus, uint8_t dev, uint8_t func, uint8_t offset, uint32_t val);
int      pci_find_device(uint16_t vendor, uint16_t device,
                         uint8_t *out_bus, uint8_t *out_dev, uint8_t *out_func);
typedef struct {
    uint8_t bus;
    uint8_t dev;
    uint8_t func;
} pci_addr_t;

int      pci_find_class(uint8_t class_code, uint8_t subclass, uint8_t prog_if,
                        uint8_t *out_bus, uint8_t *out_dev, uint8_t *out_func);
int      pci_find_class_all(uint8_t class_code, uint8_t subclass, uint8_t prog_if,
                            pci_addr_t *out, int max_count);
uint64_t pci_read_bar64(uint8_t bus, uint8_t dev, uint8_t func, int bar_idx);
void     pci_enable_bus_master(uint8_t bus, uint8_t dev, uint8_t func);

#endif
