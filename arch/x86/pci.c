/* arch/x86/pci.c — Configuration Access Mechanism #1 (стандартный на всех
 * x86 чипсетах с 1990-х, включая всё, что эмулирует QEMU/Bochs/VirtualBox).
 */
#include "ports.h"
#include "pci.h"

#define PCI_CONFIG_ADDRESS 0xCF8
#define PCI_CONFIG_DATA    0xCFC

uint32_t pci_config_read32(uint8_t bus, uint8_t dev, uint8_t func, uint8_t offset) {
    uint32_t address = (1U << 31)
        | ((uint32_t)bus << 16)
        | ((uint32_t)dev << 11)
        | ((uint32_t)func << 8)
        | (offset & 0xFC);

    outl(PCI_CONFIG_ADDRESS, address);
    return inl(PCI_CONFIG_DATA);
}

int pci_find_vga(uint8_t *out_bus, uint8_t *out_dev, uint8_t *out_func) {
    /* Полный перебор шины 0 (256 устройств max) — достаточно почти всегда:
     * видеокарта в QEMU/Bochs/VirtualBox всегда на шине 0. Перебор других
     * шин через мосты — усложнение, не нужное на этом этапе. */
    for (uint16_t dev = 0; dev < 32; dev++) {
        for (uint8_t func = 0; func < 8; func++) {
            uint32_t id = pci_config_read32((uint8_t)0, (uint8_t)dev, func, 0x00);
            uint16_t vendor = id & 0xFFFF;
            if (vendor == 0xFFFF) continue;   /* устройства нет */

            uint32_t class_reg = pci_config_read32(0, (uint8_t)dev, func, 0x08);
            uint8_t class_code = (class_reg >> 24) & 0xFF;
            uint8_t subclass   = (class_reg >> 16) & 0xFF;

            if (class_code == 0x03 && (subclass == 0x00 || subclass == 0x80)) {
                *out_bus = 0;
                *out_dev = (uint8_t)dev;
                *out_func = func;
                return 1;
            }
        }
    }
    return 0;
}

uint32_t pci_read_bar0(uint8_t bus, uint8_t dev, uint8_t func) {
    uint32_t bar0 = pci_config_read32(bus, dev, func, 0x10);
    /* бит 0 = 0 значит memory-mapped (не I/O); маскируем нижние флаговые
     * биты (для 32-битного non-prefetchable BAR это младшие 4 бита) */
    return bar0 & 0xFFFFFFF0;
}

void pci_config_write32(uint8_t bus, uint8_t dev, uint8_t func, uint8_t offset, uint32_t val) {
    uint32_t address = (1U << 31)
        | ((uint32_t)bus << 16)
        | ((uint32_t)dev << 11)
        | ((uint32_t)func << 8)
        | (offset & 0xFC);

    outl(PCI_CONFIG_ADDRESS, address);
    outl(PCI_CONFIG_DATA, val);
}

int pci_find_device(uint16_t vendor, uint16_t device,
                    uint8_t *out_bus, uint8_t *out_dev, uint8_t *out_func) {
    for (uint16_t bus = 0; bus < 256; bus++) {
        for (uint8_t d = 0; d < 32; d++) {
            uint32_t id0 = pci_config_read32((uint8_t)bus, d, 0, 0x00);
            if ((id0 & 0xFFFF) == 0xFFFF) continue;

            uint32_t hdr = pci_config_read32((uint8_t)bus, d, 0, 0x0C);
            uint8_t max_func = ((hdr >> 16) & 0x80) ? 8 : 1;

            for (uint8_t f = 0; f < max_func; f++) {
                uint32_t id = (f == 0) ? id0 : pci_config_read32((uint8_t)bus, d, f, 0x00);
                if ((id & 0xFFFF) == vendor && (id >> 16) == device) {
                    *out_bus = (uint8_t)bus;
                    *out_dev = d;
                    *out_func = f;
                    return 1;
                }
            }
        }
    }
    return 0;
}

int pci_find_class_all(uint8_t class_code, uint8_t subclass, uint8_t prog_if,
                       pci_addr_t *out, int max_count) {
    int found = 0;
    for (uint16_t bus = 0; bus < 256; bus++) {
        for (uint8_t dev = 0; dev < 32; dev++) {
            uint32_t id0 = pci_config_read32((uint8_t)bus, dev, 0, 0x00);
            if ((id0 & 0xFFFF) == 0xFFFF) continue;

            uint32_t hdr = pci_config_read32((uint8_t)bus, dev, 0, 0x0C);
            uint8_t max_func = ((hdr >> 16) & 0x80) ? 8 : 1;

            for (uint8_t func = 0; func < max_func; func++) {
                uint32_t id = (func == 0) ? id0 : pci_config_read32((uint8_t)bus, dev, func, 0x00);
                if ((id & 0xFFFF) == 0xFFFF) continue;

                uint32_t class_reg = pci_config_read32((uint8_t)bus, dev, func, 0x08);
                uint8_t cc = (class_reg >> 24) & 0xFF;
                uint8_t sc = (class_reg >> 16) & 0xFF;
                uint8_t pi = (class_reg >> 8)  & 0xFF;

                if (cc == class_code && sc == subclass && pi == prog_if) {
                    if (found < max_count) {
                        out[found].bus  = (uint8_t)bus;
                        out[found].dev  = dev;
                        out[found].func = func;
                        found++;
                    }
                    if (found >= max_count)
                        return found;
                }
            }
        }
    }
    return found;
}

int pci_find_class(uint8_t class_code, uint8_t subclass, uint8_t prog_if,
                   uint8_t *out_bus, uint8_t *out_dev, uint8_t *out_func) {
    pci_addr_t a;
    if (pci_find_class_all(class_code, subclass, prog_if, &a, 1) > 0) {
        *out_bus = a.bus;
        *out_dev = a.dev;
        *out_func = a.func;
        return 1;
    }
    return 0;
}

uint64_t pci_read_bar64(uint8_t bus, uint8_t dev, uint8_t func, int bar_idx) {
    uint8_t off = (uint8_t)(0x10 + bar_idx * 4);
    uint32_t lo = pci_config_read32(bus, dev, func, off);
    if (lo & 0x01) {
        return (uint64_t)(lo & 0xFFFFFFFCu);
    }
    uint64_t addr = (uint64_t)(lo & 0xFFFFFFF0u);
    if (((lo >> 1) & 0x03) == 0x02 && bar_idx < 5) {
        uint32_t hi = pci_config_read32(bus, dev, func, (uint8_t)(off + 4));
        addr |= ((uint64_t)hi << 32);
    }
    return addr;
}

void pci_enable_bus_master(uint8_t bus, uint8_t dev, uint8_t func) {
    uint32_t cmd = pci_config_read32(bus, dev, func, 0x04);
    cmd |= (1u << 1) | (1u << 2); /* Memory Space + Bus Master */
    pci_config_write32(bus, dev, func, 0x04, cmd);
}
