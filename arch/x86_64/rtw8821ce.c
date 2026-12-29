/* arch/x86_64/rtw8821ce.c — PCIe driver for Realtek RTL8821CE.
 *
 * Includes passive PCI/MMIO discovery, eFuse/MAC readout, RTL8821C card power
 * sequence, embedded firmware transfer via BCNQ/DDMA, PCIe ring programming
 * and MSI setup. PHY/AGC/RF tables and the 802.11 RX/TX data path are not yet
 * enabled. Register sequences are ported from Linux rtw88 (PCI/8821C sources).
 *
 * НЕ ПРОВЕРЕНО НА ЖЕЛЕЗЕ: в QEMU такого адаптера нет. Результат на реальной
 * карте нужно сверить вручную (см. docs/RTL8821CE.md).
 */
#include <stdint.h>
#include <stddef.h>
#include "hal_wifi_probe.h"
#include "pci.h"

extern const uint8_t rtw8821c_firmware[];
extern const size_t rtw8821c_firmware_size;

static uint16_t fw_le16(const uint8_t *p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}
static uint32_t fw_le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* rtw88 struct rtw_fw_hdr: 64-byte header, signature 0x8821 for 8821C.
 * The firmware's internal section layout is left untouched for the downloader. */
int hal_wifi_firmware_info(hal_wifi_fw_info_t *out) {
    const uint8_t *h = rtw8821c_firmware;
    if (!out || rtw8821c_firmware_size < 64u) return -1;
    if (fw_le16(h) != 0x8821u) return -2;
    *out = (hal_wifi_fw_info_t){0};
    out->signature = fw_le16(h + 0x00);
    out->version = fw_le16(h + 0x04);
    out->subversion = h[0x06];
    out->subindex = h[0x07];
    out->month = h[0x10];
    out->day = h[0x11];
    out->hour = h[0x12];
    out->minute = h[0x13];
    out->year = fw_le16(h + 0x14);
    out->mem_usage = h[0x18];
    out->dmem_addr = fw_le32(h + 0x20) & 0x7fffffffu;
    out->dmem_size = fw_le32(h + 0x24);
    out->emem_addr = fw_le32(h + 0x38) & 0x7fffffffu;
    out->imem_addr = fw_le32(h + 0x3c) & 0x7fffffffu;
    out->imem_size = fw_le32(h + 0x30);
    out->emem_size = (out->mem_usage & (1u << 4)) ? fw_le32(h + 0x34) : 0;
    out->image_size = (uint32_t)rtw8821c_firmware_size;
    /* rtw88 image layout: 64-byte header followed by DMEM, IMEM, EMEM.
       Each section includes its trailing 8-byte checksum trailer. */
    if (!out->dmem_size || !out->imem_size ||
        out->dmem_size > 0x40000u || out->imem_size > 0x40000u ||
        out->emem_size > 0x40000u)
        return -3;
    uint64_t expected = 64ull + out->dmem_size + 8ull +
                        out->imem_size + 8ull +
                        (out->emem_size ? out->emem_size + 8ull : 0ull);
    if (expected != rtw8821c_firmware_size) return -4;
    if (out->dmem_addr != 0x00200000u || out->imem_addr >= 0x00200000u ||
        (out->emem_size && out->emem_addr >= 0x00200000u)) return -5;
    return 0;
}
extern void hal_time_delay_ms(uint32_t ms) __attribute__((weak));
extern void pci_enable_bus_master(uint8_t bus, uint8_t dev, uint8_t func) __attribute__((weak));

extern volatile void *x86_64_map_mmio(uint64_t phys, size_t size);

#define RTW_PCI_VENDOR_REALTEK  0x10EC
#define RTW_PCI_DEVICE_8821CE_A 0xC821
#define RTW_PCI_DEVICE_8821CE_B 0xB821

#define RTW_PCI_BAR_ID          2          /* rtw_pci_io_mapping(): bar_id = 2 */
#define RTW_PCI_BAR_OFFSET      (0x10 + 4 * RTW_PCI_BAR_ID)
#define RTW_MMIO_MAP_SIZE       0x4000u    /* прямое чтение RF идёт по 0x2800..0x2BFF */

#define REG_SYS_CFG1            0x00F0u
#define BIT_RTL_ID              (1u << 23)
#define BIT_LDO                 (1u << 24)
#define BIT_RF_TYPE_ID          (1u << 27)
#define SHIFT_VENDOR_ID         16
#define SHIFT_CHIP_VER          12

#define PCI_CMD_OFFSET          0x04
#define PCI_CMD_MEM_SPACE       (1u << 1)
#define PCI_STATUS_CAP_LIST     (1u << 4)
#define PCI_CAP_PTR_OFFSET      0x34
#define PCI_CAP_ID_PM           0x01
#define PCI_PMCSR_OFFSET        0x04
#define PCI_PMCSR_STATE_MASK    0x0003u
#define PCI_PMCSR_PME_STATUS    0x8000u
#define PCI_CMD_BUS_MASTER      (1u << 2)

#define REG_EFUSE_CTRL          0x0030u
#define REG_LDO_EFUSE_CTRL      0x0034u
#define REG_EFUSE_ACCESS        0x00CFu
#define EFUSE_ACCESS_ON         0x69u
#define BIT_EF_FLAG             (1u << 31)
#define EFUSE_ADDR_SHIFT        8u
#define EFUSE_ADDR_MASK         0x3FFu
#define EFUSE_DATA_MASK         0xFFu
#define EFUSE_PHYSICAL_SIZE     512u
#define EFUSE_LOGICAL_SIZE      512u
#define EFUSE_PROTECT_SIZE      96u     /* .ptct_efuse_size в rtw8821c_hw_spec: хвост eFuse не разбирается */

static volatile uint8_t *g_mmio;           /* кэш отображения BAR2 */
static uint64_t          g_mmio_phys;
static uint8_t g_pci_bus, g_pci_dev, g_pci_func;
static uint8_t g_efuse_phy[EFUSE_PHYSICAL_SIZE];
static uint8_t g_efuse_log[EFUSE_LOGICAL_SIZE];
static int     g_efuse_decoded;   /* 1 после успешного чтения и разбора eFuse */

static int find_device(uint8_t *bus, uint8_t *dev, uint8_t *func, uint16_t *id) {
    static const uint16_t ids[] = { RTW_PCI_DEVICE_8821CE_A, RTW_PCI_DEVICE_8821CE_B };
    for (size_t i = 0; i < sizeof ids / sizeof ids[0]; i++) {
        if (pci_find_device(RTW_PCI_VENDOR_REALTEK, ids[i], bus, dev, func)) {
            *id = ids[i];
            return 1;
        }
    }
    return 0;
}

/* Состояние питания из PM capability (PMCSR[1:0]); -1, если capability нет. */
static int read_pm_state(uint8_t bus, uint8_t dev, uint8_t func) {
    uint32_t status = pci_config_read32(bus, dev, func, PCI_CMD_OFFSET) >> 16;
    if (!(status & PCI_STATUS_CAP_LIST)) return -1;

    uint8_t ptr = (uint8_t)(pci_config_read32(bus, dev, func, PCI_CAP_PTR_OFFSET) & 0xFC);
    for (int guard = 0; ptr >= 0x40 && guard < 48; guard++) {
        uint32_t hdr = pci_config_read32(bus, dev, func, ptr);
        if ((hdr & 0xFF) == PCI_CAP_ID_PM) {
            uint32_t pmcsr = pci_config_read32(bus, dev, func, (uint8_t)(ptr + 4));
            return (int)(pmcsr & 0x3);
        }
        ptr = (uint8_t)((hdr >> 8) & 0xFC);
    }
    return -1;
}

/* В тестовой сборке каждая запись в регистр и каждая пауза попадают в журнал
 * (width 0 = пауза, val = микросекунды), чтобы тест проверял ПОСЛЕДОВАТЕЛЬНОСТЬ. */
#ifdef RTW8821CE_TEST
void rtw8821ce_test_log(unsigned width, uint32_t off, uint32_t val);
#define RTW_LOG(width, off, val) rtw8821ce_test_log((width), (off), (val))
#else
#define RTW_LOG(width, off, val) ((void)0)
#endif

/* В тестовой сборке чтение регистра можно подменить (имитация аппаратуры). */
#ifdef RTW8821CE_TEST
int rtw8821ce_test_read(unsigned width, uint32_t off, uint32_t *val);
#define RTW_READ_OVERRIDE(width, off, T) \
    do { uint32_t hv_; if (rtw8821ce_test_read((width), (off), &hv_)) return (T)hv_; } while (0)
#else
#define RTW_READ_OVERRIDE(width, off, T) ((void)0)
#endif

static uint8_t r8(uint32_t off) { RTW_READ_OVERRIDE(8, off, uint8_t); return g_mmio[off]; }
static uint16_t r16(uint32_t off) { RTW_READ_OVERRIDE(16, off, uint16_t); return *(volatile uint16_t *)(g_mmio + off); }
static uint32_t r32(uint32_t off) { RTW_READ_OVERRIDE(32, off, uint32_t); return *(volatile uint32_t *)(g_mmio + off); }
static void w8(uint32_t off, uint8_t v) { RTW_LOG(8, off, v); g_mmio[off] = v; }
static void w16(uint32_t off, uint16_t v) { RTW_LOG(16, off, v); *(volatile uint16_t *)(g_mmio + off) = v; }
static void w32(uint32_t off, uint32_t v) { RTW_LOG(32, off, v); *(volatile uint32_t *)(g_mmio + off) = v; }

/* Паузы из последовательностей изготовителя (PHY/RF). */
extern void hal_time_delay_us(uint32_t us) __attribute__((weak));
static void rtw_udelay(uint32_t us) {
    RTW_LOG(0, 0, us);
#ifndef RTW8821CE_TEST
    if (hal_time_delay_us) hal_time_delay_us(us);
    else for (volatile uint32_t i = 0; i < us * 64u; i++) __asm__ volatile("pause");
#endif
}
extern uint64_t hal_time_ms(void) __attribute__((weak));
static void rtw_mdelay(uint32_t ms) {
    RTW_LOG(0, 0, ms * 1000u);
#ifndef RTW8821CE_TEST
    if (hal_time_delay_ms) hal_time_delay_ms(ms);
    else for (volatile uint32_t i = 0; i < ms * 64000u; i++) __asm__ volatile("pause");
#endif
}

/* Ожидание условия по ВРЕМЕНИ, как check_hw_ready() в rtw88: опрос каждые 50 мкс,
 * всего timeout_ms. Прежние ожидания считали итерации, и «3000 итераций» для
 * готовности прошивки давали миллисекунды вместо секунды. Без часов (тесты)
 * опрашивает 20000 раз, как rtw88. «Все единицы» считается отсутствием чипа. */
static int rtw_poll(unsigned width, uint32_t reg, uint32_t mask, uint32_t value,
                    uint32_t timeout_ms) {
    uint64_t deadline = hal_time_ms ? hal_time_ms() + timeout_ms : 0;
    const uint32_t all1 = width == 8 ? 0xFFu : width == 16 ? 0xFFFFu : 0xFFFFFFFFu;
    for (uint32_t n = 0; n < 200000000u; n++) {
        uint32_t v = width == 8 ? r8(reg) : width == 16 ? r16(reg) : r32(reg);
        if (v != all1 && (v & mask) == value) return 0;
        if (hal_time_ms) { if (hal_time_ms() >= deadline) break; }
        else if (n >= 20000u) break;
        rtw_udelay(50);
    }
    return -1;
}

static int locate_and_map(uint8_t *bus, uint8_t *dev, uint8_t *func) {
    uint16_t id;
    if (!find_device(bus, dev, func, &id)) return -1;
    uint32_t cmd = pci_config_read32(*bus, *dev, *func, PCI_CMD_OFFSET);
    if (!(cmd & PCI_CMD_MEM_SPACE))
        pci_config_write32(*bus, *dev, *func, PCI_CMD_OFFSET,
                           (cmd & 0xFFFFu) | PCI_CMD_MEM_SPACE);
    uint32_t bar = pci_config_read32(*bus, *dev, *func, RTW_PCI_BAR_OFFSET);
    if ((bar & 1u) || !(pci_read_bar64(*bus, *dev, *func, RTW_PCI_BAR_ID))) return -2;
    uint64_t phys = pci_read_bar64(*bus, *dev, *func, RTW_PCI_BAR_ID);
    if (!g_mmio || g_mmio_phys != phys) {
        g_mmio = (volatile uint8_t *)x86_64_map_mmio(phys, RTW_MMIO_MAP_SIZE);
        g_mmio_phys = phys;
    }
    if (!g_mmio) return -3;
    g_pci_bus = *bus; g_pci_dev = *dev; g_pci_func = *func;
    return 0;
}

static int pci_force_d0(uint8_t bus, uint8_t dev, uint8_t func) {
    uint32_t st = pci_config_read32(bus, dev, func, PCI_CMD_OFFSET) >> 16;
    if (!(st & PCI_STATUS_CAP_LIST)) return -1; /* PM capability отсутствует */
    uint8_t ptr = (uint8_t)(pci_config_read32(bus, dev, func, PCI_CAP_PTR_OFFSET) & 0xFC);
    for (unsigned n = 0; ptr >= 0x40 && n < 48; n++) {
        uint32_t h = pci_config_read32(bus, dev, func, ptr);
        if ((h & 0xFFu) == PCI_CAP_ID_PM) {
            uint32_t pm = pci_config_read32(bus, dev, func, (uint8_t)(ptr + PCI_PMCSR_OFFSET));
            if ((pm & PCI_PMCSR_STATE_MASK) != 0) {
                /* PMCSR — 16-битный регистр в младшей половине dword. */
                uint32_t value = pci_config_read32(bus, dev, func, (uint8_t)(ptr + PCI_PMCSR_OFFSET));
                value &= 0xFFFF0000u;
                value |= (pm & 0xFFFFu) & ~(PCI_PMCSR_STATE_MASK | PCI_PMCSR_PME_STATUS);
                pci_config_write32(bus, dev, func, (uint8_t)(ptr + PCI_PMCSR_OFFSET), value);
                if (hal_time_delay_ms) hal_time_delay_ms(20);
            }
            return 0;
        }
        uint8_t next = (uint8_t)((h >> 8) & 0xFCu);
        if (next == ptr) break;
        ptr = next;
    }
    return -1;
}

/* Physical eFuse reader: register protocol matches rtw88/efuse.c.
 * Do not leave LDO disabled or eFuse access open on an error path. */
static int read_physical_efuse(void) {
    uint8_t old_ldo = r8(REG_LDO_EFUSE_CTRL + 3);
    w8(REG_EFUSE_ACCESS, EFUSE_ACCESS_ON);
    w8(REG_LDO_EFUSE_CTRL + 3, (uint8_t)(old_ldo & ~(1u << 7)));
    uint32_t ctrl = r32(REG_EFUSE_CTRL);
    for (uint32_t a = 0; a < EFUSE_PHYSICAL_SIZE; a++) {
        uint32_t v = (ctrl & ~(EFUSE_DATA_MASK | (EFUSE_ADDR_MASK << EFUSE_ADDR_SHIFT) | BIT_EF_FLAG));
        v |= (a & EFUSE_ADDR_MASK) << EFUSE_ADDR_SHIFT;
        w32(REG_EFUSE_CTRL, v);
        unsigned wait = 100000;
        do {
            __asm__ volatile("pause");
            ctrl = r32(REG_EFUSE_CTRL);
        } while (!(ctrl & BIT_EF_FLAG) && --wait);
        if (!wait) {
            w8(REG_EFUSE_ACCESS, 0);
            w8(REG_LDO_EFUSE_CTRL + 3, old_ldo);
            return -1;
        }
        g_efuse_phy[a] = (uint8_t)(ctrl & EFUSE_DATA_MASK);
    }
    w8(REG_EFUSE_ACCESS, 0);
    w8(REG_LDO_EFUSE_CTRL + 3, old_ldo);
    return 0;
}

/* Convert Realtek 8-byte-section physical map to its 512-byte logical map. */
/* rtw_dump_logical_efuse_map() из rtw88: физическая eFuse -> логическая карта.
 * Разбирается только физическая область без защищённого хвоста (512 - 96 байт).
 * Как в rtw88, выход за границы физической или логической области — ошибка
 * (rtw88 в этом случае отказывает в инициализации), а не тихая потеря данных. */
static int decode_efuse_map(void) {
    const unsigned limit = EFUSE_PHYSICAL_SIZE - EFUSE_PROTECT_SIZE;
    for (unsigned i = 0; i < EFUSE_LOGICAL_SIZE; i++) g_efuse_log[i] = 0xFF;
    unsigned p = 0;
    while (p < limit) {
        uint8_t h1 = g_efuse_phy[p];
        uint8_t h2 = g_efuse_phy[p + 1];       /* p + 1 <= limit < размера: читать можно */
        /* invalid_efuse_header(): конец таблицы */
        if (h1 == 0xFF || ((h1 & 0x1Fu) == 0x0Fu && h2 == 0xFF)) break;
        unsigned blk, word_en;
        if ((h1 & 0x1Fu) == 0x0Fu) {           /* заголовок из 2 байт */
            blk = (((unsigned)h2 & 0xF0u) >> 1) | (((unsigned)h1 >> 5) & 0x07u);
            word_en = h2 & 0x0Fu;
            p += 2;
        } else {                               /* заголовок из 1 байта */
            blk = ((unsigned)h1 & 0xF0u) >> 4;
            word_en = h1 & 0x0Fu;
            p += 1;
        }
        for (unsigned w = 0; w < 4; w++) {
            if (word_en & (1u << w)) continue; /* слово не запрограммировано */
            unsigned log_idx = (blk << 3) + (w << 1);
            if (p + 1 > limit || log_idx + 1 > EFUSE_LOGICAL_SIZE) return -1;
            g_efuse_log[log_idx] = g_efuse_phy[p];
            g_efuse_log[log_idx + 1] = g_efuse_phy[p + 1];
            p += 2;
        }
    }
    return 0;
}
int hal_wifi_prepare(hal_wifi_init_t *out) {
    if (!out) return -1;
    *out = (hal_wifi_init_t){0};
    uint8_t bus, dev, func;
    if (locate_and_map(&bus, &dev, &func) != 0) return -2;
    out->present = 1;
    out->power_state = pci_force_d0(bus, dev, func);
    /* PCIe DMA permission is enabled, but no DMA descriptor is submitted. */
    uint32_t cmd = pci_config_read32(bus, dev, func, PCI_CMD_OFFSET);
    pci_config_write32(bus, dev, func, PCI_CMD_OFFSET,
                       (cmd & 0xFFFFu) | PCI_CMD_MEM_SPACE | PCI_CMD_BUS_MASTER);
    out->pci_enabled = 1;
    out->mmio_ready = (r32(REG_SYS_CFG1) != 0xFFFFFFFFu && r32(REG_SYS_CFG1) != 0);
    if (!out->mmio_ready) return -3;
    g_efuse_decoded = 0;
    if (read_physical_efuse() != 0) return -4;
    if (decode_efuse_map() != 0) return -5;     /* карта eFuse повреждена: rtw88 тоже отказывает */
    g_efuse_decoded = 1;
    out->efuse_read = 1;
    out->efuse_bytes = EFUSE_PHYSICAL_SIZE;
    for (unsigned i = 0; i < 6; i++) out->mac[i] = g_efuse_log[0xD0u + i];
    int all0 = 1, allf = 1;
    for (unsigned i = 0; i < 6; i++) { if (out->mac[i] != 0) all0 = 0; if (out->mac[i] != 0xFF) allf = 0; }
    out->mac_valid = !all0 && !allf && !(out->mac[0] & 1u);
    out->power_state = 0;
    return 0;
}

int hal_wifi_probe(hal_wifi_probe_t *out) {
    if (!out) return -1;
    *out = (hal_wifi_probe_t){0};
    out->pm_state = -1;

    uint8_t bus, dev, func;
    uint16_t id;
    if (!find_device(&bus, &dev, &func, &id)) return 0;

    out->found     = 1;
    out->bus       = bus;
    out->dev       = dev;
    out->func      = func;
    out->device_id = id;

    uint32_t cmd = pci_config_read32(bus, dev, func, PCI_CMD_OFFSET);
    out->pci_cmd = (uint16_t)(cmd & 0xFFFF);
    if (!(cmd & PCI_CMD_MEM_SPACE)) {
        /* Записываем только бит Memory Space; остальные биты Command сохраняем.
         * Старшие 16 бит (Status) пишем нулями: единицы там сбросили бы флаги. */
        pci_config_write32(bus, dev, func, PCI_CMD_OFFSET,
                           (cmd & 0xFFFFu) | PCI_CMD_MEM_SPACE);
        out->mem_enabled_by_us = 1;
    }

    out->pm_state = read_pm_state(bus, dev, func);

    uint32_t bar_lo = pci_config_read32(bus, dev, func, RTW_PCI_BAR_OFFSET);
    out->bar_is_mem = !(bar_lo & 1u);
    out->bar2 = out->bar_is_mem ? pci_read_bar64(bus, dev, func, RTW_PCI_BAR_ID) : 0;
    if (!out->bar_is_mem || out->bar2 == 0) return 0;

    if (!g_mmio || g_mmio_phys != out->bar2) {
        g_mmio = (volatile uint8_t *)x86_64_map_mmio(out->bar2, RTW_MMIO_MAP_SIZE);
        g_mmio_phys = out->bar2;
    }
    if (!g_mmio) return 0;
    out->mapped = 1;

    uint32_t v = *(volatile uint32_t *)(g_mmio + REG_SYS_CFG1);
    out->sys_cfg1 = v;
    out->regs_ok  = (v != 0u && v != 0xFFFFFFFFu);
    if (out->regs_ok) {
        out->cut     = (v >> SHIFT_CHIP_VER) & 0xFu;
        out->vendor  = (v >> SHIFT_VENDOR_ID) & 0xFu;
        out->mp_chip = (v & BIT_RTL_ID) ? 0 : 1;
        out->rf_2t2r = (v & BIT_RF_TYPE_ID) ? 1 : 0;
        out->ldo     = (v & BIT_LDO) ? 1 : 0;
    }
    return 0;
}

/* -------------------------------------------------------------------------
 * RTL8821C runtime bring-up (PCIe / rtw88-compatible register sequence).
 *
 * The driver intentionally keeps MAC TX/RX disabled until the per-cut PHY,
 * AGC and RF parameter tables are ported.  The rings are allocated and
 * programmed, firmware is downloaded to the device MCU, and MSI is armed,
 * but this is not yet a user-visible 802.11 network interface.
 */
extern uint64_t x86_64_virt_to_phys(const void *p) __attribute__((weak));
extern int x86_64_apic_msi_prepare(uint8_t vector, uint8_t *apic_id) __attribute__((weak));

#define RTW_FW_HDR_SIZE           64u
#define RTW_FW_CHKSUM_SIZE        8u
#define RTW_FW_MAX_CHUNK          0x1000u
#define RTW_FW_TX_DESC_SIZE       48u
#define RTW_TX_RING_SIZE          32u
#define RTW_RX_RING_SIZE          32u
#define RTW_RX_BUF_SIZE           11478u /* Linux rtw88: 11454 + 24-byte RX desc */
#define RTW_RX_BUF_STRIDE         11488u /* 16-byte aligned storage stride */
#define RTW_TXQ_COUNT             8u
#define RTW_TX_PAGE_SIZE          128u
#define RTW_TX_FIFO_SIZE          65536u
#define RTW_RSVD_DRV_PAGES        8u
#define RTW_RSVD_H2C_EXTRA_PAGES  24u
#define RTW_RSVD_H2C_STATIC_PAGES 8u
#define RTW_RSVD_H2CQ_PAGES       8u
#define RTW_RSVD_CPU_PAGES        0u
#define RTW_RSVD_FW_TXBUF_PAGES   4u
#define RTW_RSVD_PAGE_BOUNDARY    ((RTW_TX_FIFO_SIZE / RTW_TX_PAGE_SIZE) - \
                                   (RTW_RSVD_DRV_PAGES + RTW_RSVD_H2C_EXTRA_PAGES + \
                                    RTW_RSVD_H2C_STATIC_PAGES + RTW_RSVD_H2CQ_PAGES + \
                                    RTW_RSVD_CPU_PAGES + RTW_RSVD_FW_TXBUF_PAGES))

#define REG_CR                    0x0100u
#define REG_TXDMA_PQ_MAP          0x010Cu
#define REG_MCUFW_CTRL            0x0080u
#define REG_SYS_FUNC_EN           0x0002u
#define REG_RSV_CTRL              0x001Cu
#define REG_CPU_DMEM_CON           0x1080u   /* было 0x0108: опечатка, см. reg.h rtw88 */
#define REG_SYS_CLK_CTRL           0x0008u
#define REG_DDMA_CH0SA             0x1200u
#define REG_DDMA_CH0DA             0x1204u
#define REG_DDMA_CH0CTRL           0x1208u
#define REG_TXDMA_STATUS           0x0210u
#define REG_FIFOPAGE_CTRL_2        0x0204u
#define BIT_BCN_VALID_V1           (1u << 15)  /* бит готовности страницы (reg.h rtw88) */
#define REG_FW_DBG7                0x10FCu
#define REG_FIFOPAGE_INFO_1        0x0230u
#define REG_RQPN_CTRL_2            0x022Cu
#define REG_H2CQ_CSR               0x1330u
#define REG_BCN_CTRL               0x0550u
#define REG_FWHW_TXQ_CTRL          0x0420u
#define REG_RTK_PCI_CTRL           0x0300u
#define BIT_PCI_RST_TRXDMA_INTF    (1u << 20)
#define BIT_PCI_RX_TAG_EN          (1u << 15)
#define BIT_PCI_BCNQ_FLAG          (1u << 4)
#define BIT_H2CQ_CLR_HOST_IDX      (1u << 16)
#define BIT_H2CQ_CLR_HW_IDX        (1u << 8)
#define REG_RTK_PCI_TXBD_DESA_BCNQ 0x0308u
#define REG_RTK_PCI_TXBD_DESA_H2CQ 0x1320u
#define REG_RTK_PCI_TXBD_DESA_MGMT 0x0310u
#define REG_RTK_PCI_TXBD_DESA_VOQ  0x0318u
#define REG_RTK_PCI_TXBD_DESA_VIQ  0x0320u
#define REG_RTK_PCI_TXBD_DESA_BEQ  0x0328u
#define REG_RTK_PCI_TXBD_DESA_BKQ  0x0330u
#define REG_RTK_PCI_TXBD_DESA_RXQ  0x0338u
#define REG_RTK_PCI_TXBD_DESA_HI0Q 0x0340u
#define REG_RTK_PCI_TXBD_NUM_H2CQ  0x1328u
#define REG_RTK_PCI_TXBD_NUM_MGMTQ 0x0380u
#define REG_RTK_PCI_TXBD_NUM_RXQ   0x0382u
#define REG_RTK_PCI_TXBD_NUM_VOQ   0x0384u
#define REG_RTK_PCI_TXBD_NUM_VIQ   0x0386u
#define REG_RTK_PCI_TXBD_NUM_BEQ   0x0388u
#define REG_RTK_PCI_TXBD_NUM_BKQ   0x038Au
#define REG_RTK_PCI_TXBD_NUM_HI0Q  0x038Cu
#define REG_RTK_PCI_TXBD_RWPTR_CLR 0x039Cu
#define REG_RTK_PCI_TXBD_BCN_WORK  0x0383u
#define REG_HIMR0                  0x00B0u
#define REG_HISR0                  0x00B4u
#define REG_HIMR1                  0x00B8u
#define REG_HISR1                  0x00BCu
#define REG_HIMR3                  0x10B8u
#define REG_HISR3                  0x10BCu
#define REG_RXPSEL                 0x0808u
#define REG_AFE_XTAL_CTRL          0x0024u
#define REG_AFE_PLL_CTRL           0x0028u
#define REG_RF_CTRL                0x001Fu
#define REG_WLRF1                  0x00ECu

#define BIT_MCUFWDL_EN             (1u << 0)
#define BIT_FW_INIT_RDY            (1u << 15)
#define BIT_FW_DW_RDY              (1u << 14)
#define BIT_DMEM_CHKSUM_OK          (1u << 6)
#define BIT_DMEM_DW_OK              (1u << 5)
#define BIT_IMEM_CHKSUM_OK          (1u << 4)
#define BIT_IMEM_DW_OK              (1u << 3)
#define BIT_FW_READY               (BIT_FW_INIT_RDY | BIT_FW_DW_RDY | \
                                    BIT_DMEM_DW_OK | BIT_IMEM_DW_OK | \
                                    BIT_DMEM_CHKSUM_OK | BIT_IMEM_CHKSUM_OK)
#define BIT_DDMA_OWN               (1u << 31)
#define BIT_DDMA_DDMA_MODE         (1u << 26)   /* было 1<<30; сейчас не используется */
#define BIT_DDMA_CHKSUM_EN         (1u << 29)
#define BIT_DDMA_CHKSUM_STS        (1u << 27)
#define BIT_DDMA_RESET_CHKSUM      (1u << 25)
#define BIT_DDMA_CHKSUM_CONT       (1u << 24)
#define BIT_DDMA_LENGTH_MASK       0x0003FFFFu   /* BIT_MASK_DDMACH0_DLEN: 18 бит */
#define RTW_OCPBASE_TXBUF           0x18780000u
#define RTW_OCPBASE_DMEM            0x00200000u
#define RTW_MSI_VECTOR              0x51u

struct rtw_txbd {
    uint16_t buf_size;
    uint16_t psb_len;
    uint32_t dma;
} __attribute__((packed));

struct rtw_rxbd {
    uint16_t buf_size;
    uint16_t total_pkt_size;
    uint32_t dma;
} __attribute__((packed));

/* Eight PCIe queues: BCN, H2C, MGMT, VO, VI, BE, BK, HI0. */
static struct rtw_txbd g_tx_ring[RTW_TXQ_COUNT][RTW_TX_RING_SIZE][2]
    __attribute__((aligned(4096)));
static struct rtw_rxbd g_rx_ring[RTW_RX_RING_SIZE]
    __attribute__((aligned(4096)));
/* Состояние приёма (rtw_ring::r.rp/wp и rtw_pci::rx_tag в rtw88). Физические адреса буферов
 * хранятся отдельно: дескриптор в памяти пишет и сама карта. */
static uint32_t g_rx_dma[RTW_RX_RING_SIZE];
static uint32_t g_rx_rp, g_rx_wp;
static uint16_t g_rx_tag;
static int      g_rx_ready;        /* 1: можно вызывать hal_wifi_rx_poll() */
static uint8_t  g_channel;         /* текущий канал, 0 — не выбран */
static uint8_t g_rx_buffers[RTW_RX_RING_SIZE][RTW_RX_BUF_STRIDE]
    __attribute__((aligned(4096)));
static uint8_t g_fw_tx_packet[RTW_FW_TX_DESC_SIZE + RTW_FW_MAX_CHUNK]
    __attribute__((aligned(4096)));
static uint32_t g_wifi_irq_count, g_wifi_tx_done_count, g_wifi_fw_event_count;
static int g_wifi_rings_ready, g_wifi_fw_ready, g_wifi_msi_ready;

static uint64_t rtw_dma_phys(const void *p) {
    if (!x86_64_virt_to_phys) return UINT64_MAX;
    return x86_64_virt_to_phys(p);
}

static int rtw_dma32(const void *p, uint32_t *out) {
    uint64_t pa = rtw_dma_phys(p);
    if (pa == UINT64_MAX || pa > 0xFFFFFFFFull) return -1;
    *out = (uint32_t)pa;
    return 0;
}

static void rtw_dma_wmb(void) {
    __asm__ volatile("mfence" ::: "memory");
}



static int rtw_wait_reg8(uint32_t reg, uint8_t mask, uint8_t value,
                         uint32_t attempts) {
    while (attempts--) {
        uint8_t v = r8(reg);
        if (v != 0xFFu && (v & mask) == value) return 0;
        __asm__ volatile("pause");
    }
    return -1;
}

static void rtw_update_reg8(uint32_t reg, uint8_t mask, uint8_t value) {
    uint8_t v = r8(reg);
    w8(reg, (uint8_t)((v & (uint8_t)~mask) | (value & mask)));
}

static void rtw_txdesc_put_le32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
    p[2] = (uint8_t)(v >> 16);
    p[3] = (uint8_t)(v >> 24);
}

static uint16_t rtw_txdesc_get_le16(const uint8_t *p) {
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

/* RTL8821C PCIe card-dis-to-card-emu-to-active sequence from the
 * rtw8821c power-flow table. Only commands marked ALL or PCI are executed;
 * USB/SDIO-only transitions are intentionally excluded. */
static int rtw_card_power_on(void) {
    /* CARD_DIS -> CARD_EMU */
    rtw_update_reg8(0x0005u, (1u << 7) | (1u << 4) | (1u << 3), 0);
    w8(0x0300u, 0);
    w8(0x0301u, 0);

    /* CARD_EMU -> ACT. Keep every mask/value pair from the PCI power table. */
    rtw_update_reg8(0x0005u, (1u << 4) | (1u << 3) | (1u << 2), 0);
    rtw_update_reg8(0x0075u, 1u << 0, 1u << 0);
    if (rtw_wait_reg8(0x0006u, 1u << 1, 1u << 1, 500000u) != 0) return -1;
    rtw_update_reg8(0x0075u, 1u << 0, 0);
    rtw_update_reg8(0x0006u, 1u << 0, 1u << 0);
    rtw_update_reg8(0x0005u, 1u << 7, 0);
    rtw_update_reg8(0x0005u, (1u << 4) | (1u << 3), 0);
    rtw_update_reg8(0x0005u, 1u << 0, 1u << 0);
    if (rtw_wait_reg8(0x0005u, 1u << 0, 0, 500000u) != 0) return -2;
    rtw_update_reg8(0x0020u, 1u << 3, 1u << 3);
    rtw_update_reg8(0x0074u, 1u << 5, 1u << 5);
    rtw_update_reg8(0x0022u, 1u << 1, 0);
    rtw_update_reg8(0x0062u, (1u << 7) | (1u << 6) | (1u << 5),
                    (1u << 7) | (1u << 6) | (1u << 5));
    rtw_update_reg8(0x0061u, (1u << 7) | (1u << 6) | (1u << 5), 0);
    rtw_update_reg8(0x007Cu, 1u << 1, 0);

    /* Readback flushes the PCIe posted writes and confirms that the MAC
       register window is still responding before firmware DMA is armed. */
    if (r8(0x0005u) == 0xFFu || r8(0x0006u) == 0xFFu) return -3;
    return 0;
}

static int rtw_init_dma_rings(int after_firmware) {
    static const uint32_t tx_base[RTW_TXQ_COUNT] = {
        REG_RTK_PCI_TXBD_DESA_BCNQ, REG_RTK_PCI_TXBD_DESA_H2CQ,
        REG_RTK_PCI_TXBD_DESA_MGMT, REG_RTK_PCI_TXBD_DESA_VOQ,
        REG_RTK_PCI_TXBD_DESA_VIQ, REG_RTK_PCI_TXBD_DESA_BEQ,
        REG_RTK_PCI_TXBD_DESA_BKQ, REG_RTK_PCI_TXBD_DESA_HI0Q
    };
    static const uint32_t tx_count_reg[RTW_TXQ_COUNT] = {
        0, REG_RTK_PCI_TXBD_NUM_H2CQ, REG_RTK_PCI_TXBD_NUM_MGMTQ,
        REG_RTK_PCI_TXBD_NUM_VOQ, REG_RTK_PCI_TXBD_NUM_VIQ,
        REG_RTK_PCI_TXBD_NUM_BEQ, REG_RTK_PCI_TXBD_NUM_BKQ,
        REG_RTK_PCI_TXBD_NUM_HI0Q
    };
    uint32_t rx_pa;
    uint32_t i;

    /* Rings and backing buffers are coherent static memory.  Reinitialize
       both descriptor contents and buffers on the post-firmware HCI reset. */
    for (i = 0; i < RTW_TXQ_COUNT; i++)
        for (uint32_t j = 0; j < RTW_TX_RING_SIZE; j++) {
            for (uint32_t k = 0; k < 2; k++) {
                g_tx_ring[i][j][k].buf_size = 0;
                g_tx_ring[i][j][k].psb_len = 0;
                g_tx_ring[i][j][k].dma = 0;
            }
        }
    for (i = 0; i < RTW_RX_RING_SIZE; i++) {
        g_rx_ring[i].buf_size = 0;
        g_rx_ring[i].total_pkt_size = 0;
        g_rx_ring[i].dma = 0;
    }

    /* Match rtw_pci_reset_buf_desc(): enable PCIe BD registers and install
       one BCN ring plus H2C/MGMT/VO/VI/BE/BK/HI rings and the MPDU RX ring. */
    w8(REG_RTK_PCI_CTRL + 3u,
       (uint8_t)(r8(REG_RTK_PCI_CTRL + 3u) | 0xF7u));

    for (i = 0; i < RTW_TXQ_COUNT; i++) {
        uint32_t pa;
        if (rtw_dma32(&g_tx_ring[i][0][0], &pa) != 0) return -1;
        if (pa & 0xFu) return -2;
        w32(tx_base[i], pa);
        if (tx_count_reg[i]) w16(tx_count_reg[i], RTW_TX_RING_SIZE);
    }

    if (rtw_dma32(&g_rx_ring[0], &rx_pa) != 0) return -3;
    w32(REG_RTK_PCI_TXBD_DESA_RXQ, rx_pa);
    w16(REG_RTK_PCI_TXBD_NUM_RXQ, RTW_RX_RING_SIZE);

    for (i = 0; i < RTW_RX_RING_SIZE; i++) {
        uint32_t buf_pa;
        if (rtw_dma32(&g_rx_buffers[i][0], &buf_pa) != 0) return -4;
        if (buf_pa & 0xFu) return -5;
        g_rx_ring[i].buf_size = RTW_RX_BUF_SIZE;
        g_rx_ring[i].total_pkt_size = 0;
        g_rx_ring[i].dma = buf_pa;
        g_rx_dma[i] = buf_pa;
    }
    g_rx_rp = g_rx_wp = 0;         /* rtw_pci_reset_buf_desc(): rp = wp = 0 */
    g_rx_tag = 0;                  /* rtw_pci_dma_reset(): rx_tag = 0 */
    g_rx_ready = 0;
    g_channel = 0;

    /* The 8821C is WCPU_3081: clear host and firmware H2C queue indices in
       one write, as rtw88 does, then reset all queue read/write pointers. */
    w32(REG_RTK_PCI_TXBD_RWPTR_CLR, 0xFFFFFFFFu);
    w32(REG_H2CQ_CSR, r32(REG_H2CQ_CSR) |
                         BIT_H2CQ_CLR_HOST_IDX | BIT_H2CQ_CLR_HW_IDX);
    rtw_dma_wmb();

    if (after_firmware) {
        g_rx_tag = 0;
        /* rtw_pci_dma_reset(): reset the TRx DMA interface and enable RX tag
           sequencing. RX packet delivery remains masked until parser exists. */
        w32(REG_RTK_PCI_CTRL, r32(REG_RTK_PCI_CTRL) |
                                  BIT_PCI_RST_TRXDMA_INTF | BIT_PCI_RX_TAG_EN);
        (void)r32(REG_RTK_PCI_CTRL);
    }

    g_wifi_rings_ready = 1;
    return 0;
}

static void rtw_txdesc_build(uint8_t *desc, uint32_t payload_len) {
    /* RTL8821C 48-byte TX descriptor. Reserved-page packets use BCN queue
       selector 16, LAST_SEGMENT, DISQSELSEQ and hardware sequence number. */
    uint32_t dw0 = (payload_len & 0xFFFFu) |
                   (RTW_FW_TX_DESC_SIZE << 16) |
                   (1u << 26) | (1u << 31);
    uint32_t dw1 = (0x10u << 8);
    uint32_t dw8 = (1u << 15); /* EN_HWSEQ */
    uint16_t checksum = 0;
    for (unsigned i = 0; i < RTW_FW_TX_DESC_SIZE; i++) desc[i] = 0;
    rtw_txdesc_put_le32(desc + 0, dw0);
    rtw_txdesc_put_le32(desc + 4, dw1);
    rtw_txdesc_put_le32(desc + 32, dw8);

    /* rtw88 fill_txdesc_checksum_common(): XOR the first 16 LE16 words and
       store the result in W7[15:0] (bytes 28..29), not bytes 30..31. */
    for (unsigned i = 0; i < 16; i++)
        checksum ^= rtw_txdesc_get_le16(desc + i * 2u);
    desc[28] = (uint8_t)checksum;
    desc[29] = (uint8_t)(checksum >> 8);
}

#ifdef RTW8821CE_TEST
void rtw8821ce_test_txdesc(uint8_t *desc, uint32_t payload_len) {
    rtw_txdesc_build(desc, payload_len);
}
#endif


/* Write one 0x1000-byte-or-smaller firmware fragment through the RTL8821C
 * reserved-page beacon queue, then wait until hardware releases its BD. */

/* Диагностика отказа загрузки прошивки: какой шаг упал и состояние регистров в
 * этот момент. Выводится командой wifistart (стадия 4). */
struct rtw_fw_diag {
    uint8_t  section;        /* 0 = DMEM, 1 = IMEM, 2 = EMEM */
    uint8_t  step;           /* 1 страница, 2 DDMA, 3 сумма секции, 4 флаги MCU, 5 готовность FW, 6 образ */
    int8_t   sub;
    uint32_t offset;         /* смещение внутри секции */
    uint16_t fifopage2, psb_len;
    uint32_t ddma, mcufw, dbg7;
    uint8_t  bcn_work;
};
static struct rtw_fw_diag g_fw_diag;

static void rtw_fw_diag_note(uint8_t step, int sub) {
    g_fw_diag.step      = step;
    g_fw_diag.sub       = (int8_t)sub;
    g_fw_diag.fifopage2 = r16(REG_FIFOPAGE_CTRL_2);
    g_fw_diag.ddma      = r32(REG_DDMA_CH0CTRL);
    g_fw_diag.mcufw     = r32(REG_MCUFW_CTRL);
    g_fw_diag.dbg7      = r32(REG_FW_DBG7);
    g_fw_diag.bcn_work  = r8(REG_RTK_PCI_TXBD_BCN_WORK);
    g_fw_diag.psb_len   = *(volatile uint16_t *)&g_tx_ring[0][0][0].psb_len;
}
static int rtw_send_firmware_page(uint16_t page, const uint8_t *data, uint32_t size) {
    uint32_t packet_pa;
    uint8_t bcn_ctrl, cr1, fwhw, work;
    int rc = 0;
    if (!data || !size || size > RTW_FW_MAX_CHUNK || size > 0xFFFFu) { rtw_fw_diag_note(1, -1); return -1; }
    if (rtw_dma32(g_fw_tx_packet, &packet_pa) != 0) { rtw_fw_diag_note(1, -2); return -2; }

    rtw_txdesc_build(g_fw_tx_packet, size);
    for (uint32_t i = 0; i < size; i++)
        g_fw_tx_packet[RTW_FW_TX_DESC_SIZE + i] = data[i];

    g_tx_ring[0][0][0].buf_size = RTW_FW_TX_DESC_SIZE;
    g_tx_ring[0][0][0].psb_len = (uint16_t)(((size + RTW_FW_TX_DESC_SIZE +
                                              RTW_TX_PAGE_SIZE - 1u) /
                                             RTW_TX_PAGE_SIZE) | 0x8000u);
    g_tx_ring[0][0][0].dma = packet_pa;
    g_tx_ring[0][0][1].buf_size = (uint16_t)size;
    g_tx_ring[0][0][1].psb_len = 0;
    g_tx_ring[0][0][1].dma = packet_pa + RTW_FW_TX_DESC_SIZE;
    rtw_dma_wmb();

    /* Exact rtw_fw_write_data_rsvd_page sequence: select page and mark valid,
       enable software beacon, suspend beacon generation/TSF update, and stop
       the firmware beacon-download arbitration while host BCNQ is active. */
    w16(REG_FIFOPAGE_CTRL_2,
        (uint16_t)((page & 0x0FFFu) | (1u << 15)));
    cr1 = r8(REG_CR + 1u);
    w8(REG_CR + 1u, (uint8_t)(cr1 | 0x01u)); /* BIT_ENSWBCN >> 8 */
    bcn_ctrl = r8(REG_BCN_CTRL);
    w8(REG_BCN_CTRL, (uint8_t)((bcn_ctrl & ~(1u << 3)) | (1u << 4)));
    fwhw = r8(REG_FWHW_TXQ_CTRL + 2u);
    w8(REG_FWHW_TXQ_CTRL + 2u, (uint8_t)(fwhw & ~(1u << 6)));

    work = r8(REG_RTK_PCI_TXBD_BCN_WORK);
    w8(REG_RTK_PCI_TXBD_BCN_WORK, (uint8_t)(work | BIT_PCI_BCNQ_FLAG));
    (void)r32(REG_TXDMA_STATUS); /* flush posted MMIO writes */

    /* Как rtw_fw_write_data_rsvd_page(): ждём BCN_VALID_V1 в FIFOPAGE_CTRL_2 (его
     * выставляет аппаратура, когда страница записана в TX FIFO). Бит владения в
     * дескрипторе BCN-очереди для этого не годится: его сброс не гарантирован. */
    if (rtw_poll(16, REG_FIFOPAGE_CTRL_2, BIT_BCN_VALID_V1, BIT_BCN_VALID_V1, 1000u) != 0) {
        rtw_fw_diag_note(1, -3);
        rc = -3;
    }

    /* Linux restores this register to fifo.rsvd_boundary | BCN_VALID.  For
       RTL8821C: 65536-byte TX FIFO / 128-byte pages, 8 driver + 24 H2C-extra
       + 8 H2C-static + 8 H2C + 4 FW-TXBUF pages => boundary 460. */
    w16(REG_FIFOPAGE_CTRL_2,
        (uint16_t)(RTW_RSVD_PAGE_BOUNDARY | (1u << 15)));
    w8(REG_BCN_CTRL, bcn_ctrl);
    w8(REG_FWHW_TXQ_CTRL + 2u, fwhw);
    w8(REG_CR + 1u, cr1);
    (void)r16(REG_FIFOPAGE_CTRL_2);
    return rc;
}

static int rtw_ddma_copy(uint32_t src, uint32_t dst, uint32_t size, int first) {
    uint32_t ctrl = BIT_DDMA_CHKSUM_EN | BIT_DDMA_OWN | (size & BIT_DDMA_LENGTH_MASK);
    if (!first) ctrl |= BIT_DDMA_CHKSUM_CONT;
    if (rtw_poll(32, REG_DDMA_CH0CTRL, BIT_DDMA_OWN, 0, 1000u) != 0) { rtw_fw_diag_note(2, -1); return -1; }
    w32(REG_DDMA_CH0SA, src);
    w32(REG_DDMA_CH0DA, dst);
    rtw_dma_wmb();
    w32(REG_DDMA_CH0CTRL, ctrl);
    if (rtw_poll(32, REG_DDMA_CH0CTRL, BIT_DDMA_OWN, 0, 1000u) != 0) { rtw_fw_diag_note(2, -2); return -2; }
    /* Контрольная сумма копится между кусками (CHKSUM_CONT), поэтому бит ошибки
     * после промежуточного куска ничего не значит: rtw88 читает его ОДИН раз,
     * когда секция передана целиком (rtw_download_section). */
    return 0;
}
static int rtw_download_section(uint8_t section_id, const uint8_t *section, uint32_t dst,
                                uint32_t section_size) {
    uint32_t off = 0;
    int first = 1;
    uint32_t v = r32(REG_DDMA_CH0CTRL);
    w32(REG_DDMA_CH0CTRL, v | BIT_DDMA_RESET_CHKSUM);
    g_fw_diag.section = section_id;
    while (off < section_size) {
        uint32_t n = section_size - off;
        if (n > RTW_FW_MAX_CHUNK) n = RTW_FW_MAX_CHUNK;
        g_fw_diag.offset = off;
        if (rtw_send_firmware_page(0, section + off, n) != 0) return -1;
        if (rtw_ddma_copy(RTW_OCPBASE_TXBUF + RTW_FW_TX_DESC_SIZE,
                          dst + off, n, first) != 0) return -2;
        first = 0;
        off += n;
    }

    /* check_fw_checksum() из rtw88: после ВСЕЙ секции читаем бит ошибки суммы и
     * выставляем флаги IMEM/DMEM: DW_OK всегда, CHKSUM_OK только без ошибки. */
    int bad = (r32(REG_DDMA_CH0CTRL) & BIT_DDMA_CHKSUM_STS) != 0;
    uint8_t fw = r8(REG_MCUFW_CTRL);
    if (dst < RTW_OCPBASE_DMEM) {
        fw |= BIT_IMEM_DW_OK;
        if (bad) fw &= (uint8_t)~BIT_IMEM_CHKSUM_OK; else fw |= BIT_IMEM_CHKSUM_OK;
    } else {
        fw |= BIT_DMEM_DW_OK;
        if (bad) fw &= (uint8_t)~BIT_DMEM_CHKSUM_OK; else fw |= BIT_DMEM_CHKSUM_OK;
    }
    w8(REG_MCUFW_CTRL, fw);
    if (bad) { g_fw_diag.offset = section_size; rtw_fw_diag_note(3, -3); return -3; }
    return 0;
}
static void rtw_wlan_cpu_enable(int enable) {
    if (enable) {
        w8(REG_RSV_CTRL + 1, (uint8_t)(r8(REG_RSV_CTRL + 1) | 0x01u));
        w8(REG_SYS_FUNC_EN + 1, (uint8_t)(r8(REG_SYS_FUNC_EN + 1) | 0x04u));
    } else {
        w8(REG_SYS_FUNC_EN + 1, (uint8_t)(r8(REG_SYS_FUNC_EN + 1) & ~0x04u));
        w8(REG_RSV_CTRL + 1, (uint8_t)(r8(REG_RSV_CTRL + 1) & ~0x01u));
    }
}


static int rtw_firmware_download(void) {
    hal_wifi_fw_info_t fw;
    uint32_t txdma_map, cr, h2c_csr, rqpn_ctrl;
    uint16_t fifopage;
    uint8_t bcn_ctrl;
    const uint8_t *section;
    uint32_t dmem_n, imem_n, emem_n;
    uint32_t dmem_addr, imem_addr, emem_addr;
    int rc = -1;

    g_fw_diag = (struct rtw_fw_diag){0};
    if (hal_wifi_firmware_info(&fw) != 0) { rtw_fw_diag_note(6, -1); return -1; }
    dmem_n = fw.dmem_size + RTW_FW_CHKSUM_SIZE;
    imem_n = fw.imem_size + RTW_FW_CHKSUM_SIZE;
    emem_n = fw.emem_size ? fw.emem_size + RTW_FW_CHKSUM_SIZE : 0;
    dmem_addr = fw.dmem_addr; imem_addr = fw.imem_addr; emem_addr = fw.emem_addr;

    rtw_wlan_cpu_enable(0);

    /* Backup the six registers that rtw88 temporarily reconfigures for the
       firmware-download high-priority queue. */
    txdma_map = r8(REG_TXDMA_PQ_MAP + 1);
    cr = r8(REG_CR);
    h2c_csr = r32(REG_H2CQ_CSR);
    fifopage = r16(REG_FIFOPAGE_INFO_1);
    rqpn_ctrl = r32(REG_RQPN_CTRL_2);
    bcn_ctrl = r8(REG_BCN_CTRL);

    w8(REG_TXDMA_PQ_MAP + 1, (uint8_t)(2u << 6));
    w8(REG_CR, 0x05u); /* HCI TX DMA + TX DMA; all other MAC engines remain off */
    w32(REG_H2CQ_CSR, 1u << 31);
    w16(REG_FIFOPAGE_INFO_1, 0x0200u);
    w32(REG_RQPN_CTRL_2, rqpn_ctrl | (1u << 31));
    w8(REG_BCN_CTRL, (uint8_t)((bcn_ctrl & ~(1u << 3)) | (1u << 4)));

    /* Reset WLAN platform/CPU while preserving the original clock sequence. */
    w8(REG_CPU_DMEM_CON + 2, (uint8_t)(r8(REG_CPU_DMEM_CON + 2) & ~0x01u));
    w8(REG_SYS_CLK_CTRL + 1, (uint8_t)(r8(REG_SYS_CLK_CTRL + 1) & ~(1u << 6)));
    w8(REG_CPU_DMEM_CON + 2, (uint8_t)(r8(REG_CPU_DMEM_CON + 2) | 0x01u));
    w8(REG_SYS_CLK_CTRL + 1, (uint8_t)(r8(REG_SYS_CLK_CTRL + 1) | (1u << 6)));

    /* Keep non-download clock bits as rtw88 does; turn on MCUFWDL_EN. */
    w16(REG_MCUFW_CTRL, (uint16_t)((r16(REG_MCUFW_CTRL) & 0x3800u) | BIT_MCUFWDL_EN));
    section = rtw8821c_firmware + RTW_FW_HDR_SIZE;
    if (rtw_download_section(0, section, dmem_addr, dmem_n) != 0) goto out_restore;
    section += dmem_n;
    if (rtw_download_section(1, section, imem_addr, imem_n) != 0) goto out_restore;
    section += imem_n;
    if (emem_n && rtw_download_section(2, section, emem_addr, emem_n) != 0) goto out_restore;

    rc = 0;
out_restore:
    /* Restore PCIe TX FIFO routing before completing MCU boot. */
    w8(REG_TXDMA_PQ_MAP + 1, (uint8_t)txdma_map);
    w8(REG_CR, (uint8_t)cr);
    w32(REG_H2CQ_CSR, h2c_csr);
    w16(REG_FIFOPAGE_INFO_1, fifopage);
    w32(REG_RQPN_CTRL_2, rqpn_ctrl);
    w8(REG_BCN_CTRL, bcn_ctrl);

    if (rc != 0) {
        w8(REG_MCUFW_CTRL, (uint8_t)(r8(REG_MCUFW_CTRL) & ~BIT_MCUFWDL_EN));
        rtw_wlan_cpu_enable(1);
        return -2;
    }

    w32(REG_TXDMA_STATUS, (1u << 2)); /* clear BTI page overflow latch */
    uint16_t fw_ctrl = r16(REG_MCUFW_CTRL);
    if ((fw_ctrl & (BIT_IMEM_CHKSUM_OK | BIT_DMEM_CHKSUM_OK)) !=
        (BIT_IMEM_CHKSUM_OK | BIT_DMEM_CHKSUM_OK)) {
        rtw_fw_diag_note(4, -3);
        rtw_wlan_cpu_enable(1);
        return -3;
    }
    fw_ctrl = (uint16_t)((fw_ctrl | BIT_FW_DW_RDY) & ~BIT_MCUFWDL_EN);
    w16(REG_MCUFW_CTRL, fw_ctrl);
    rtw_wlan_cpu_enable(1);

    /* FW_READY includes checksum, download-done and MCU init-ready bits. */
    /* download_firmware_validate(): до 1 с, как check_hw_ready() в rtw88. */
    if (rtw_poll(16, REG_MCUFW_CTRL, BIT_FW_READY, BIT_FW_READY, 1000u) != 0) {
        rtw_fw_diag_note(5, -4);
        return -4;
    }
    g_wifi_fw_ready = 1;
    return 0;
}

static int rtw_enable_msi(void) {
    uint8_t ptr;
    uint8_t apic_id = 0;
    if (!x86_64_apic_msi_prepare ||
        x86_64_apic_msi_prepare(RTW_MSI_VECTOR, &apic_id) != 0) return -1;
    uint32_t status = pci_config_read32(g_pci_bus, g_pci_dev, g_pci_func, 0x04u) >> 16;
    if (!(status & PCI_STATUS_CAP_LIST)) return -2;
    ptr = (uint8_t)(pci_config_read32(g_pci_bus, g_pci_dev, g_pci_func,
                                      PCI_CAP_PTR_OFFSET) & 0xFCu);
    for (unsigned n = 0; ptr >= 0x40 && n < 48; n++) {
        uint32_t cap = pci_config_read32(g_pci_bus, g_pci_dev, g_pci_func, ptr);
        if ((cap & 0xFFu) == 0x05u) {
            uint16_t ctl = (uint16_t)(cap >> 16);
            uint8_t is64 = (uint8_t)((ctl >> 7) & 1u);
            uint32_t addr = 0xFEE00000u | ((uint32_t)apic_id << 12);
            uint32_t data_off = (uint32_t)ptr + (is64 ? 12u : 8u);
            uint32_t d;
            ctl = (uint16_t)((ctl & ~(7u << 4)) | 1u); /* one vector, MSI on */
            pci_config_write32(g_pci_bus, g_pci_dev, g_pci_func,
                               (uint8_t)(ptr + 4u), addr);
            if (is64)
                pci_config_write32(g_pci_bus, g_pci_dev, g_pci_func,
                                   (uint8_t)(ptr + 8u), 0);
            d = pci_config_read32(g_pci_bus, g_pci_dev, g_pci_func,
                                  (uint8_t)data_off);
            d = (d & 0xFFFF0000u) | RTW_MSI_VECTOR;
            pci_config_write32(g_pci_bus, g_pci_dev, g_pci_func,
                               (uint8_t)data_off, d);
            uint32_t h = pci_config_read32(g_pci_bus, g_pci_dev, g_pci_func,
                                           (uint8_t)(ptr + 0u));
            h = (h & 0x0000FFFFu) | ((uint32_t)ctl << 16);
            pci_config_write32(g_pci_bus, g_pci_dev, g_pci_func, ptr, h);
            uint32_t cmd = pci_config_read32(g_pci_bus, g_pci_dev, g_pci_func, PCI_CMD_OFFSET);
            cmd = (cmd & 0xFFFFu) | (1u << 10); /* disable INTx */
            pci_config_write32(g_pci_bus, g_pci_dev, g_pci_func, PCI_CMD_OFFSET, cmd);
            g_wifi_msi_ready = 1;
            return 0;
        }
        uint8_t next = (uint8_t)((cap >> 8) & 0xFCu);
        if (next == ptr) break;
        ptr = next;
    }
    return -3;
}

/* ======================================================================
 * Инициализация PHY/RF: порт rtw8821c_phy_set_param() из Linux rtw88.
 *
 * Что делает: включает домены BB и RF, загружает таблицы MAC, BB, AGC
 * (и AGC-BTG для RFE 2 и 4), подстраивает кварц по eFuse и грузит таблицу
 * радио (RF path A). Все значения берутся из таблиц rtw88
 * (rtw8821c_phy_tables.inc, получен скриптом из rtw8821c_table.c);
 * ни одно число здесь не придумано. Условия IF/ELIF/ELSE в таблицах
 * вычисляются по ревизии кристалла, типу корпуса и RFE option из eFuse.
 *
 * Не делает (отдельные этапы): rtw_mac_init (очереди/страницы/WMAC), выбор
 * канала и таблицы мощности, калибровки, приём кадров.
 * ====================================================================== */

#define REG_CCK0_FAREPORT        0x0A2Cu
#define REG_TXSF2                0x0A24u
#define REG_TXSF6                0x0A28u
#define REG_TXFILTER             0x0AACu
#define REG_RFE_CTRL8            0x0CB4u
#define REG_RF_SIPI_A            0x0C90u    /* chip->rf_sipi_addr[RF_PATH_A] */
#define REG_BF_GROUP_BITMAP      0x1C94u
#define REG_MU_TX_CTL            0x14C0u
#define REG_WMAC_MU_BF_OPTION    0x167Cu
#define REG_WMAC_MU_BF_CTL       0x1680u
#define REG_TXBF_CTRL            0x042Cu
#define REG_NDPA_OPT_CTRL        0x045Fu
#define REG_BBPSF_CTRL           0x06DCu

#define BIT_FEN_PCIEA            (1u << 6)
#define BIT_FEN_BB_RSTB          (1u << 0)
#define BIT_FEN_BB_GLB_RST       (1u << 1)
#define BIT_RF_EN                (1u << 0)
#define BIT_RF_RSTB              (1u << 1)
#define BIT_RF_SDM_RSTB          (1u << 2)
#define BIT_RX_PSEL_RST          ((1u << 28) | (1u << 29))
#define RFREG_MASK               0xFFFFFu
#define DESC_RATE6M              0x04u

#define PHY_COND_INTF_PCIE       (1u << 0)  /* INTF_PCIE */
#define PHY_BRANCH_IF            0u
#define PHY_BRANCH_ELIF          1u
#define PHY_BRANCH_ELSE          2u
#define PHY_BRANCH_ENDIF         3u

#include "rtw8821c_phy_tables.inc"

/* Поддерживаемые RFE option — как rtw8821c_rfe_defs[] (индексы 0, 2, 4, 6). */
static int rtw_rfe_supported(unsigned rfe_option) {
    return rfe_option == 0 || rfe_option == 2 || rfe_option == 4 || rfe_option == 6;
}
/* Таблица AGC-BTG (type2) задана для RFE 2 и 4. */
static int rtw_rfe_has_btg(unsigned rfe_option) {
    return rfe_option == 2 || rfe_option == 4;
}

struct rtw_phy_cond {          /* rtw_phy_cond из rtw88 (little-endian) */
    uint8_t rfe, intf, pkg, cut;
};

static struct rtw_phy_cond g_phy_drv_cond;   /* условия «железа» (hal->phy_cond) */
static uint32_t g_phy_cfg_count;
static uint32_t g_phy_ch_param[3];           /* hal->ch_param: нужны при выборе канала */

static void rtw_write32_mask(uint32_t addr, uint32_t mask, uint32_t data) {
    uint32_t shift = (uint32_t)__builtin_ctz(mask);
    uint32_t orig = r32(addr);
    w32(addr, (orig & ~mask) | ((data << shift) & mask));
}

/* rtw_phy_write_rf_reg_sipi() для 8821C: запись всего 20-битного слова. */
static void rtw_rf_write(uint32_t addr, uint32_t data) {
    uint32_t v = (((addr & 0xFFu) << 20) | (data & RFREG_MASK)) & 0x0FFFFFFFu;
    w32(REG_RF_SIPI_A, v);
    rtw_udelay(13);
}

static void rtw_cfg_mac(uint32_t addr, uint32_t data) { w8(addr, (uint8_t)data); }
static void rtw_cfg_agc(uint32_t addr, uint32_t data) { w32(addr, data); }

static void rtw_cfg_bb(uint32_t addr, uint32_t data) {
    if (addr == 0xFE)      rtw_mdelay(50);
    else if (addr == 0xFD) rtw_mdelay(5);
    else if (addr == 0xFC) rtw_mdelay(1);
    else if (addr == 0xFB) rtw_udelay(50);
    else if (addr == 0xFA) rtw_udelay(5);
    else if (addr == 0xF9) rtw_udelay(1);
    else                   w32(addr, data);
}

static void rtw_cfg_rf(uint32_t addr, uint32_t data) {
    if (addr == 0xFFE) {
        rtw_mdelay(50);
    } else if (addr == 0xFE) {
        rtw_udelay(100);
    } else {
        rtw_rf_write(addr, data);
        rtw_udelay(1);
    }
}

static struct rtw_phy_cond rtw_decode_cond(uint32_t w) {
    struct rtw_phy_cond c;
    c.rfe  = (uint8_t)(w & 0xFFu);
    c.intf = (uint8_t)((w >> 8) & 0xFu);
    c.pkg  = (uint8_t)((w >> 12) & 0xFu);
    c.cut  = (uint8_t)((w >> 24) & 0xFu);
    return c;
}

/* check_positive() из rtw88 для 8821C. */
static int rtw_check_positive(struct rtw_phy_cond cond) {
    const struct rtw_phy_cond drv = g_phy_drv_cond;
    if (cond.cut && cond.cut != drv.cut) return 0;
    if (cond.pkg && cond.pkg != drv.pkg) return 0;
    if (cond.intf && cond.intf != drv.intf) return 0;
    if (cond.rfe != drv.rfe) return 0;
    return 1;
}

/* rtw_parse_tbl_phy_cond(): пары u32 — либо (адрес, данные), либо условие. */
static void rtw_parse_tbl(const uint32_t *p, size_t words,
                          void (*do_cfg)(uint32_t addr, uint32_t data)) {
    struct rtw_phy_cond pos_cond = {0, 0, 0, 0};
    int is_matched = 1, is_skipped = 0;
    for (size_t i = 0; i + 1 < words; i += 2) {
        uint32_t a = p[i], b = p[i + 1];
        if (a & (1u << 31)) {                          /* pos */
            switch ((a >> 28) & 3u) {
            case PHY_BRANCH_ENDIF: is_matched = 1; is_skipped = 0; break;
            case PHY_BRANCH_ELSE:  is_matched = is_skipped ? 0 : 1; break;
            case PHY_BRANCH_IF:
            case PHY_BRANCH_ELIF:
            default:               pos_cond = rtw_decode_cond(a); break;
            }
        } else if (a & (1u << 30)) {                   /* neg */
            if (!is_skipped) {
                if (rtw_check_positive(pos_cond)) { is_matched = 1; is_skipped = 1; }
                else                              { is_matched = 0; is_skipped = 0; }
            } else {
                is_matched = 0;
            }
        } else if (is_matched) {
            do_cfg(a, b);
            g_phy_cfg_count++;
        }
    }
}

/* rtw_phy_load_tables() для 8821C: rfk_init_tbl у чипа нет. */
static void rtw_phy_load_tables(unsigned rfe_option, unsigned rfe_option_full) {
    rtw_parse_tbl(rtw8821c_mac, RTW8821C_MAC_COUNT, rtw_cfg_mac);
    rtw_parse_tbl(rtw8821c_bb,  RTW8821C_BB_COUNT,  rtw_cfg_bb);
    rtw_parse_tbl(rtw8821c_agc, RTW8821C_AGC_COUNT, rtw_cfg_agc);
    if (rtw_rfe_has_btg(rfe_option))
        rtw_parse_tbl(rtw8821c_agc_btg_type2, RTW8821C_AGC_BTG_TYPE2_COUNT, rtw_cfg_agc);

    if (rfe_option_full <= 0x2Fu && rfe_option_full >= 0x28u)
        w32(REG_RFE_CTRL8, 0x00000073u);
    else if (rfe_option_full == 4u)
        w32(REG_RFE_CTRL8, 0x20000077u);
    else
        w32(REG_RFE_CTRL8, 0x10000077u);

    rtw_parse_tbl(rtw8821c_rf_a, RTW8821C_RF_A_COUNT, rtw_cfg_rf);
}

/* rtw_bf_phy_init() + запись 0x1C94 из rtw8821c_phy_bf_init(). */
static void rtw_phy_bf_init(void) {
    uint32_t tmp32 = r32(REG_MU_TX_CTL);
    tmp32 |= (1u << 16);                       /* BIT_MU_P1_WAIT_STATE_EN */
    tmp32 &= ~(0xFu << 12);                    /* BIT_MASK_R_MU_RL */
    tmp32 |= (0xAu << 12) & (0xFu << 12);      /* retry_limit = 0xA */
    tmp32 &= ~(1u << 7);                       /* BIT_EN_MU_MIMO */
    tmp32 &= ~0x3Fu;                           /* BIT_MASK_R_MU_TABLE_VALID */
    w32(REG_MU_TX_CTL, tmp32);

    w8(REG_WMAC_MU_BF_OPTION, (uint8_t)((3u << 4) | (1u << 6)));
    w16(REG_WMAC_MU_BF_CTL, 0);
    w32(REG_TXBF_CTRL, r32(REG_TXBF_CTRL) | (1u << 30));   /* BIT_USE_NDPA_PARAMETER */
    w8(REG_NDPA_OPT_CTRL, 0x10);
    rtw_write32_mask(REG_BBPSF_CTRL, 0x3Fu << 24, DESC_RATE6M);
    w32(REG_BF_GROUP_BITMAP, 0xAFFFAFFFu);
}

/* rtw8821c_phy_set_param(). Возвращает 0 или HAL_WIFI_PHY_E_*; диагностику
 * кладёт в st. Перед записью радио проверяет eFuse и поддерживаемый RFE. */
static int rtw_phy_set_param(hal_wifi_start_status_t *st) {
    if (!g_efuse_decoded) return HAL_WIFI_PHY_E_NOEFUSE;

    uint32_t cfg1 = r32(REG_SYS_CFG1);
    if (cfg1 == 0xFFFFFFFFu || cfg1 == 0) return HAL_WIFI_PHY_E_NORESP;
    if (cfg1 & BIT_RF_TYPE_ID) return HAL_WIFI_PHY_E_RFTYPE;       /* 2T2R: не 8821C */

    /* Поля eFuse — как rtw8821c_read_efuse() и rtw_chip_efuse_info_setup(). */
    unsigned rfe_full   = g_efuse_log[0xCAu];
    unsigned rfe_option = rfe_full & 0x1Fu;
    unsigned pkg_type   = (rfe_full & (1u << 5)) ? 1u : 0u;
    unsigned xtal       = g_efuse_log[0xB9u];
    if (xtal == 0xFFu) xtal = 0;                                    /* rtw88: 0xFF -> 0 */
    unsigned crystal_cap = xtal & 0x3Fu;
    unsigned cut = (cfg1 >> SHIFT_CHIP_VER) & 0xFu;

    st->phy_cut = (uint8_t)cut;
    st->phy_pkg = (uint8_t)pkg_type;
    st->phy_rfe_full = (uint8_t)rfe_full;
    st->phy_crystal_cap = (uint8_t)crystal_cap;

    if (!rtw_rfe_supported(rfe_option)) return HAL_WIFI_PHY_E_RFE;

    /* rtw_phy_setup_phy_cond(): cut/pkg 0 кодируются как 15, RFE = байт >> 3. */
    g_phy_drv_cond.cut  = (uint8_t)(cut ? cut : 15u);
    g_phy_drv_cond.pkg  = (uint8_t)(pkg_type ? pkg_type : 15u);
    g_phy_drv_cond.intf = PHY_COND_INTF_PCIE;
    g_phy_drv_cond.rfe  = (uint8_t)(rfe_full >> 3);
    g_phy_cfg_count = 0;

    /* power on BB/RF domain */
    uint8_t val = r8(REG_SYS_FUNC_EN);
    val |= BIT_FEN_PCIEA;
    w8(REG_SYS_FUNC_EN, val);

    /* toggle BB reset */
    val |= BIT_FEN_BB_RSTB | BIT_FEN_BB_GLB_RST;
    w8(REG_SYS_FUNC_EN, val);
    val &= (uint8_t)~(BIT_FEN_BB_RSTB | BIT_FEN_BB_GLB_RST);
    w8(REG_SYS_FUNC_EN, val);
    val |= BIT_FEN_BB_RSTB | BIT_FEN_BB_GLB_RST;
    w8(REG_SYS_FUNC_EN, val);

    w8(REG_RF_CTRL, BIT_RF_EN | BIT_RF_RSTB | BIT_RF_SDM_RSTB);
    rtw_udelay(10);
    w8(REG_WLRF1 + 3, BIT_RF_EN | BIT_RF_RSTB | BIT_RF_SDM_RSTB);
    rtw_udelay(10);

    /* Защита, которой нет в rtw88: если BB после включения не отвечает, не
     * сыплем сотни записей в «молчащий» чип. */
    if (r32(REG_RXPSEL) == 0xFFFFFFFFu) return HAL_WIFI_PHY_E_NORESP;

    /* pre init before header files config */
    w32(REG_RXPSEL, r32(REG_RXPSEL) & ~BIT_RX_PSEL_RST);

    rtw_phy_load_tables(rfe_option, rfe_full);

    rtw_write32_mask(REG_AFE_XTAL_CTRL, 0x7E000000u, crystal_cap);
    rtw_write32_mask(REG_AFE_PLL_CTRL, 0x7Eu, crystal_cap);
    rtw_write32_mask(REG_CCK0_FAREPORT, (1u << 18) | (1u << 22), 0);

    /* post init after header files config */
    w32(REG_RXPSEL, r32(REG_RXPSEL) | BIT_RX_PSEL_RST);
    g_phy_ch_param[0] = r32(REG_TXSF2);
    g_phy_ch_param[1] = r32(REG_TXSF6);
    g_phy_ch_param[2] = r32(REG_TXFILTER);

    /* rtw_phy_init() и rtw8821c_pwrtrack_init() у 8821C — только программное
     * состояние (DIG, CCK PD, подстройка мощности), регистров не пишут. */
    rtw_phy_bf_init();

    st->phy_cfg_count = g_phy_cfg_count;
    return 0;
}

#ifdef RTW8821CE_TEST
/* Тестовые входы: прогон таблиц и всей инициализации на подменённых регистрах. */
uint32_t rtw8821ce_test_load_tables(unsigned cut, unsigned pkg, unsigned rfe_full) {
    g_phy_drv_cond.cut  = (uint8_t)(cut ? cut : 15u);
    g_phy_drv_cond.pkg  = (uint8_t)(pkg ? pkg : 15u);
    g_phy_drv_cond.intf = PHY_COND_INTF_PCIE;
    g_phy_drv_cond.rfe  = (uint8_t)(rfe_full >> 3);
    g_phy_cfg_count = 0;
    rtw_phy_load_tables(rfe_full & 0x1Fu, rfe_full);
    return g_phy_cfg_count;
}

int rtw8821ce_test_phy_set_param(const uint8_t *efuse_log, int decoded,
                                 hal_wifi_start_status_t *st) {
    for (unsigned i = 0; i < EFUSE_LOGICAL_SIZE; i++) g_efuse_log[i] = efuse_log[i];
    g_efuse_decoded = decoded;
    return rtw_phy_set_param(st);
}

uint32_t rtw8821ce_test_ch_param(unsigned i) { return g_phy_ch_param[i % 3]; }
int rtw8821ce_test_firmware_download(void) { return rtw_firmware_download(); }
int rtw8821ce_test_decode_efuse(const uint8_t *phy, uint8_t *log) {
    for (unsigned i = 0; i < EFUSE_PHYSICAL_SIZE; i++) g_efuse_phy[i] = phy[i];
    int r = decode_efuse_map();
    for (unsigned i = 0; i < EFUSE_LOGICAL_SIZE; i++) log[i] = g_efuse_log[i];
    return r;
}
int rtw8821ce_test_read_physical_efuse(uint8_t *phy_out) {
    int r = read_physical_efuse();
    for (unsigned i = 0; i < EFUSE_PHYSICAL_SIZE; i++) phy_out[i] = g_efuse_phy[i];
    return r;
}
int rtw8821ce_test_card_power_on(void) { return rtw_card_power_on(); }
int rtw8821ce_test_init_rings(int after_fw) { return rtw_init_dma_rings(after_fw); }
int rtw8821ce_test_enable_msi(uint8_t bus, uint8_t dev, uint8_t func, int *ready) {
    g_pci_bus = bus; g_pci_dev = dev; g_pci_func = func;
    g_wifi_msi_ready = 0;
    int r = rtw_enable_msi();
    *ready = g_wifi_msi_ready;
    return r;
}
void rtw8821ce_test_irq_counts(uint32_t *irq, uint32_t *tx, uint32_t *fw) {
    *irq = g_wifi_irq_count; *tx = g_wifi_tx_done_count; *fw = g_wifi_fw_event_count;
}
void rtw8821ce_test_rx_ring(uint32_t i, uint16_t *buf_size, uint32_t *dma) {
    *buf_size = g_rx_ring[i].buf_size; *dma = g_rx_ring[i].dma;
}
void rtw8821ce_test_dirty_rings(void) {
    for (uint32_t i = 0; i < RTW_TXQ_COUNT; i++)
        for (uint32_t j = 0; j < RTW_TX_RING_SIZE; j++)
            for (uint32_t k = 0; k < 2; k++) {
                g_tx_ring[i][j][k].buf_size = 0xA5A5; g_tx_ring[i][j][k].psb_len = 0x5A5A;
                g_tx_ring[i][j][k].dma = 0xDEADBEEFu;
            }
    for (uint32_t i = 0; i < RTW_RX_RING_SIZE; i++) {
        g_rx_ring[i].buf_size = 0xA5A5; g_rx_ring[i].total_pkt_size = 0x5A5A; g_rx_ring[i].dma = 0xDEADBEEFu;
    }
}
int rtw8821ce_test_tx_rings_zero(void) {
    for (uint32_t i = 0; i < RTW_TXQ_COUNT; i++)
        for (uint32_t j = 0; j < RTW_TX_RING_SIZE; j++)
            for (uint32_t k = 0; k < 2; k++)
                if (g_tx_ring[i][j][k].buf_size || g_tx_ring[i][j][k].psb_len || g_tx_ring[i][j][k].dma)
                    return 0;
    return 1;
}
unsigned rtw8821ce_test_tx_ring_size(void) { return RTW_TX_RING_SIZE; }
unsigned rtw8821ce_test_rx_ring_size(void) { return RTW_RX_RING_SIZE; }
unsigned rtw8821ce_test_rx_buf_size(void) { return RTW_RX_BUF_SIZE; }
void rtw8821ce_test_fw_diag(uint8_t *section, uint8_t *step, int8_t *sub, uint32_t *offset) {
    *section = g_fw_diag.section; *step = g_fw_diag.step; *sub = g_fw_diag.sub; *offset = g_fw_diag.offset;
}
void rtw8821ce_test_cfg_bb(uint32_t addr, uint32_t data) { rtw_cfg_bb(addr, data); }
void rtw8821ce_test_cfg_rf(uint32_t addr, uint32_t data) { rtw_cfg_rf(addr, data); }
#endif

/* ======================================================================
 * Инициализация MAC: порт rtw_mac_init() из Linux rtw88 для RTL8821C (PCIe,
 * процессор 3081). Порядок как в rtw_power_on(): кольца DMA -> питание ->
 * прошивка -> rtw_mac_init() -> phy_set_param() -> hci start.
 *
 *   rtw_init_trx_cfg():  txdma_queue_mapping, priority_queue_cfg, init_h2c
 *   chip->ops->mac_init: rtw8821c_mac_init (протокол, EDCA, WMAC)
 *   rtw_drv_info_cfg(), rtw_hci_interface_cfg() (у 8821C пустая)
 *
 * Константы получены скриптом из заголовков rtw88 (rtw8821c_mac_defs.inc).
 * Не делает: канал, мощность, калибровки, приём кадров.
 * ====================================================================== */

#include "rtw8821c_mac_defs.inc"

/* Раскладка TX FIFO (rtw_fifo_conf) — считается как rtw_set_trx_fifo_info(). */
struct rtw_fifo_conf {
    uint16_t rsvd_drv_pg_num, txff_pg_num, rsvd_pg_num, acq_pg_num, rsvd_boundary;
    uint16_t rsvd_drv_addr, rsvd_h2c_info_addr, rsvd_h2c_sta_info_addr, rsvd_h2cq_addr;
    uint16_t rsvd_cpu_instr_addr, rsvd_fw_txbuf_addr, rsvd_csibuf_addr;
    uint16_t pubq_pages;                  /* то, что priority_queue_cfg() отдаёт общей очереди */
};
static struct rtw_fifo_conf g_fifo;

#define HAL_WIFI_MAC_E_FIFO     -1       /* раскладка страниц не сходится (-ENOMEM/-EINVAL) */
#define HAL_WIFI_MAC_E_LLT      -2       /* AUTO_LLT не завершился (-EBUSY) */
#define HAL_WIFI_MAC_E_H2C      -3       /* очередь H2C не пуста (-EINVAL) */

static void rtw_set8(uint32_t reg, uint8_t bits)    { w8(reg, (uint8_t)(r8(reg) | bits)); }
static void rtw_clr8(uint32_t reg, uint8_t bits)    { w8(reg, (uint8_t)(r8(reg) & ~bits)); }
static void rtw_set32(uint32_t reg, uint32_t bits)  { w32(reg, r32(reg) | bits); }
static void rtw_clr32(uint32_t reg, uint32_t bits)  { w32(reg, r32(reg) & ~bits); }

/* rtw_set_trx_fifo_info(): процессор 3081, поэтому служебные страницы считаются с конца FIFO. */
static int rtw_set_trx_fifo_info(void) {
    struct rtw_fifo_conf *f = &g_fifo;
    const uint16_t csi = RTW8821C_CSI_BUF_PG_NUM;
    uint16_t cur;

    f->rsvd_drv_pg_num = RTW8821C_RSVD_DRV_PG_NUM;
    f->txff_pg_num = (uint16_t)(RTW8821C_TXFF_SIZE / TX_PAGE_SIZE);
    f->rsvd_pg_num = (uint16_t)(f->rsvd_drv_pg_num + RSVD_PG_H2C_EXTRAINFO_NUM +
                                RSVD_PG_H2C_STATICINFO_NUM + RSVD_PG_H2CQ_NUM +
                                RSVD_PG_CPU_INSTRUCTION_NUM + RSVD_PG_FW_TXBUF_NUM + csi);
    if (f->rsvd_pg_num > f->txff_pg_num) return HAL_WIFI_MAC_E_FIFO;

    f->acq_pg_num = (uint16_t)(f->txff_pg_num - f->rsvd_pg_num);
    f->rsvd_boundary = (uint16_t)(f->txff_pg_num - f->rsvd_pg_num);

    cur = f->txff_pg_num;
    cur = (uint16_t)(cur - csi);                          f->rsvd_csibuf_addr = cur;
    cur = (uint16_t)(cur - RSVD_PG_FW_TXBUF_NUM);         f->rsvd_fw_txbuf_addr = cur;
    cur = (uint16_t)(cur - RSVD_PG_CPU_INSTRUCTION_NUM);  f->rsvd_cpu_instr_addr = cur;
    cur = (uint16_t)(cur - RSVD_PG_H2CQ_NUM);             f->rsvd_h2cq_addr = cur;
    cur = (uint16_t)(cur - RSVD_PG_H2C_STATICINFO_NUM);   f->rsvd_h2c_sta_info_addr = cur;
    cur = (uint16_t)(cur - RSVD_PG_H2C_EXTRAINFO_NUM);    f->rsvd_h2c_info_addr = cur;
    cur = (uint16_t)(cur - f->rsvd_drv_pg_num);           f->rsvd_drv_addr = cur;

    if (f->rsvd_boundary != f->rsvd_drv_addr) return HAL_WIFI_MAC_E_FIFO;
    return 0;
}

/* txdma_queue_mapping() для PCIe: rqpn_table_8821c[1]. */
static void rtw_txdma_queue_mapping(void) {
    uint16_t map = 0;
    map |= BIT_TXDMA_HIQ_MAP(RTW8821C_PCIE_DMA_MAP_HI);
    map |= BIT_TXDMA_MGQ_MAP(RTW8821C_PCIE_DMA_MAP_MG);
    map |= BIT_TXDMA_BKQ_MAP(RTW8821C_PCIE_DMA_MAP_BK);
    map |= BIT_TXDMA_BEQ_MAP(RTW8821C_PCIE_DMA_MAP_BE);
    map |= BIT_TXDMA_VIQ_MAP(RTW8821C_PCIE_DMA_MAP_VI);
    map |= BIT_TXDMA_VOQ_MAP(RTW8821C_PCIE_DMA_MAP_VO);
    w16(REG_TXDMA_PQ_MAP, map);

    w8(REG_CR, 0);
    w8(REG_CR, MAC_TRX_ENABLE);
    w32(REG_H2CQ_CSR, BIT_H2CQ_FULL);                    /* процессор 3081 */
}

/* priority_queue_cfg() + __priority_queue_cfg(): page_table_8821c[1]. */
static int rtw_priority_queue_cfg(void) {
    int rc = rtw_set_trx_fifo_info();
    if (rc) return rc;

    const uint16_t pubq = (uint16_t)(g_fifo.acq_pg_num - RTW8821C_PCIE_PG_HQ - RTW8821C_PCIE_PG_LQ -
                                     RTW8821C_PCIE_PG_NQ - RTW8821C_PCIE_PG_EXQ - RTW8821C_PCIE_PG_GAPQ);
    g_fifo.pubq_pages = pubq;

    w16(REG_FIFOPAGE_INFO_1, RTW8821C_PCIE_PG_HQ);
    w16(REG_FIFOPAGE_INFO_2, RTW8821C_PCIE_PG_LQ);
    w16(REG_FIFOPAGE_INFO_3, RTW8821C_PCIE_PG_NQ);
    w16(REG_FIFOPAGE_INFO_4, RTW8821C_PCIE_PG_EXQ);
    w16(REG_FIFOPAGE_INFO_5, pubq);
    rtw_set32(REG_RQPN_CTRL_2, BIT_LD_RQPN);

    w16(REG_FIFOPAGE_CTRL_2, g_fifo.rsvd_boundary);
    rtw_set8(REG_FWHW_TXQ_CTRL + 2, (uint8_t)(BIT_EN_WR_FREE_TAIL >> 16));

    w16(REG_BCNQ_BDNY_V1, g_fifo.rsvd_boundary);
    w16(REG_FIFOPAGE_CTRL_2 + 2, g_fifo.rsvd_boundary);
    w16(REG_BCNQ1_BDNY_V1, g_fifo.rsvd_boundary);
    w32(REG_RXFF_BNDY, RTW8821C_RXFF_SIZE - C2H_PKT_BUF - 1);

    rtw_set8(REG_AUTO_LLT_V1, BIT_AUTO_INIT_LLT_V1);
    /* check_hw_ready(): 1000 опросов по 10 мкс = 10 мс, чтение 32 бита. */
    if (rtw_poll(32, REG_AUTO_LLT_V1, BIT_AUTO_INIT_LLT_V1, 0, 10u) != 0)
        return HAL_WIFI_MAC_E_LLT;

    w8(REG_CR + 3, 0);
    return 0;
}

/* init_h2c(): процессор 3081. Очередь H2C резервируется в конце TX FIFO и должна быть пуста. */
static int rtw_init_h2c(void) {
    const uint32_t h2cq_addr = (uint32_t)g_fifo.rsvd_h2cq_addr << TX_PAGE_SIZE_SHIFT;
    const uint32_t h2cq_size = (uint32_t)RSVD_PG_H2CQ_NUM << TX_PAGE_SIZE_SHIFT;
    uint32_t v32;
    uint8_t v8;

    v32 = r32(REG_H2C_HEAD);      v32 = (v32 & 0xFFFC0000u) | h2cq_addr;  w32(REG_H2C_HEAD, v32);
    v32 = r32(REG_H2C_READ_ADDR); v32 = (v32 & 0xFFFC0000u) | h2cq_addr;  w32(REG_H2C_READ_ADDR, v32);
    v32 = r32(REG_H2C_TAIL);      v32 &= 0xFFFC0000u; v32 |= (h2cq_addr + h2cq_size); w32(REG_H2C_TAIL, v32);

    v8 = r8(REG_H2C_INFO);              v8 = (uint8_t)((v8 & 0xFCu) | 0x01u); w8(REG_H2C_INFO, v8);
    v8 = r8(REG_H2C_INFO);              v8 = (uint8_t)((v8 & 0xFBu) | 0x04u); w8(REG_H2C_INFO, v8);
    v8 = r8(REG_TXDMA_OFFSET_CHK + 1);  v8 = (uint8_t)((v8 & 0x7Fu) | 0x80u); w8(REG_TXDMA_OFFSET_CHK + 1, v8);

    const uint32_t wp = r32(REG_H2C_PKT_WRITEADDR) & 0x3FFFFu;
    const uint32_t rp = r32(REG_H2C_PKT_READADDR) & 0x3FFFFu;
    const uint32_t h2cq_free = wp >= rp ? h2cq_size - (wp - rp) : rp - wp;
    if (h2cq_size != h2cq_free) return HAL_WIFI_MAC_E_H2C;
    return 0;
}

/* rtw8821c_mac_init(): протокол, EDCA, WMAC. */
static void rtw8821c_mac_init_chip(void) {
    uint32_t value32;
    uint16_t pre_txcnt;

    /* protocol configuration */
    w8(REG_AMPDU_MAX_TIME_V1, WLAN_AMPDU_MAX_TIME);
    rtw_set8(REG_TX_HANG_CTRL, BIT_EN_EOF_V1);
    pre_txcnt = WLAN_PRE_TXCNT_TIME_TH | BIT_EN_PRECNT;
    w8(REG_PRECNT_CTRL, (uint8_t)(pre_txcnt & 0xFF));
    w8(REG_PRECNT_CTRL + 1, (uint8_t)(pre_txcnt >> 8));
    value32 = WLAN_RTS_LEN_TH | (WLAN_RTS_TX_TIME_TH << 8) |
              (WLAN_MAX_AGG_PKT_LIMIT << 16) | ((uint32_t)WLAN_RTS_MAX_AGG_PKT_LIMIT << 24);
    w32(REG_PROT_MODE_CTRL, value32);
    w16(REG_BAR_MODE_CTRL + 2, (uint16_t)(WLAN_BAR_RETRY_LIMIT | WLAN_RA_TRY_RATE_AGG_LIMIT << 8));
    w8(REG_FAST_EDCA_VOVI_SETTING, FAST_EDCA_VO_TH);
    w8(REG_FAST_EDCA_VOVI_SETTING + 2, FAST_EDCA_VI_TH);
    w8(REG_FAST_EDCA_BEBK_SETTING, FAST_EDCA_BE_TH);
    w8(REG_FAST_EDCA_BEBK_SETTING + 2, FAST_EDCA_BK_TH);
    rtw_set8(REG_INIRTS_RATE_SEL, BIT(5));

    /* EDCA configuration */
    rtw_clr8(REG_TIMER0_SRC_SEL, BIT_TSFT_SEL_TIMER0);
    w16(REG_TXPAUSE, 0);
    w8(REG_SLOT, WLAN_SLOT_TIME);
    w8(REG_PIFS, WLAN_PIFS_TIME);
    w32(REG_SIFS, WLAN_SIFS_CFG);
    w16(REG_EDCA_VO_PARAM + 2, WLAN_VO_TXOP_LIMIT);
    w16(REG_EDCA_VI_PARAM + 2, WLAN_VI_TXOP_LIMIT);
    w32(REG_RD_NAV_NXT, WLAN_NAV_CFG);
    w16(REG_RXTSF_OFFSET_CCK, WLAN_RX_TSF_CFG);

    /* Set beacon control - enable TSF and other related functions */
    rtw_set8(REG_BCN_CTRL, BIT_EN_BCN_FUNCTION);

    /* Set send beacon related registers */
    w32(REG_TBTT_PROHIBIT, WLAN_TBTT_TIME);
    w8(REG_DRVERLYINT, WLAN_DRV_EARLY_INT);
    w8(REG_BCNDMATIM, WLAN_BCN_DMA_TIME);
    rtw_clr8(REG_TX_PTCL_CTRL + 1, (uint8_t)(BIT_SIFS_BK_EN >> 8));

    /* WMAC configuration */
    w16(REG_RXFLTMAP0, WLAN_RX_FILTER0);
    w16(REG_RXFLTMAP1, WLAN_RX_FILTER1);
    w16(REG_RXFLTMAP2, WLAN_RX_FILTER2);
    w32(REG_RCR, WLAN_RCR_CFG);
    w8(REG_RX_PKT_LIMIT, WLAN_RXPKT_MAX_SZ_512);
    w8(REG_TCR + 2, WLAN_TX_FUNC_CFG2);
    w8(REG_TCR + 1, WLAN_TX_FUNC_CFG1);
    w8(REG_ACKTO_CCK, 0x40);
    rtw_set8(REG_WMAC_TRXPTCL_CTL_H, BIT(1));
    rtw_set8(REG_SND_PTCL_CTRL, BIT_DIS_CHK_VHTSIGB_CRC);
    w32(REG_WMAC_OPTION_FUNCTION + 8, WLAN_MAC_OPT_FUNC2);
    w8(REG_WMAC_OPTION_FUNCTION + 4, WLAN_MAC_OPT_NORM_FUNC1);
}

/* rtw_drv_info_cfg(). */
static void rtw_drv_info_cfg(void) {
    uint8_t v8;
    w8(REG_RX_DRVINFO_SZ, PHY_STATUS_SIZE);
    v8 = r8(REG_TRXFF_BNDY + 1);                /* процессор 3081 */
    v8 &= 0xF0u;
    v8 |= 0x0Fu;                                /* for rxdesc len = 0 issue */
    w8(REG_TRXFF_BNDY + 1, v8);
    rtw_set32(REG_RCR, BIT_APP_PHYSTS);
    rtw_clr32(REG_WMAC_OPTION_FUNCTION + 4, BIT(8) | BIT(9));
}

/* rtw_mac_init(): rtw_init_trx_cfg() -> mac_init -> drv_info_cfg -> hci interface_cfg.
 * Возвращает 0 или HAL_WIFI_MAC_E_*. rtw_hci_interface_cfg() у 8821C пустая
 * (rtw_pci_interface_cfg что-то делает только для 8822C). */
static int rtw_mac_init(void) {
    int rc;
    rtw_txdma_queue_mapping();
    rc = rtw_priority_queue_cfg();
    if (rc) return rc;
    rc = rtw_init_h2c();
    if (rc) return rc;
    rtw8821c_mac_init_chip();
    rtw_drv_info_cfg();
    return 0;
}

#ifdef RTW8821CE_TEST
int rtw8821ce_test_mac_init(void) { return rtw_mac_init(); }
void rtw8821ce_test_fifo(uint16_t *boundary, uint16_t *pubq, uint16_t *h2cq, uint16_t *drv) {
    *boundary = g_fifo.rsvd_boundary; *pubq = g_fifo.pubq_pages;
    *h2cq = g_fifo.rsvd_h2cq_addr;   *drv = g_fifo.rsvd_drv_addr;
}
#endif

/* ======================================================================
 * Приём кадров из кольца RX (опросом): порт rtw_pci_rx_napi() и разбора
 * дескриптора rtw_rx_query_rx_desc() + query_phy_status() для RTL8821C.
 *
 * Для каждого готового элемента кольца проверяется тег, разбирается 24-байтовый
 * RX-дескриптор, при наличии PHY-статуса считается уровень сигнала, затем кадр
 * отдаётся обработчику, а буфер возвращается карте. Кадр действителен ТОЛЬКО на
 * время вызова обработчика. Не делает: выбор канала, расшифровку, разбор 802.11.
 * ====================================================================== */

#include "rtw8821c_rx_defs.inc"

#define FIELD_GET32(mask, v)  (((v) & (mask)) >> __builtin_ctz(mask))
#define IEEE80211_MAX_MPDU_LEN_VHT_11454  11454u     /* include/linux/ieee80211.h */
#define IEEE80211_FCS_LEN                 4u

static hal_wifi_rx_stats_t g_rx_stats;

static void rtw_dma_rmb(void) { __asm__ volatile("" ::: "memory"); }   /* x86: чтения не переставляются */

/* Слово little-endian из буфера (дескриптор и PHY-статус хранятся в порядке байт карты). */
static uint32_t rtw_le32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

/* get_cck_rx_pwr(): уровень CCK-сигнала по усилению LNA и VGA. Таблица зависит от RFE-опции:
 * 0 — первая таблица, иначе вторая. Недопустимый индекс LNA даёт -120, как в rtw88. */
static int8_t rtw_cck_rx_pwr(uint32_t lna_idx, uint32_t vga_idx, int *known) {
    const int8_t *tbl; unsigned n;
    *known = 1;
    if (!g_efuse_decoded) { *known = 0; return -120; }    /* RFE неизвестен: сигнал не вычисляем */
    if ((g_efuse_log[0xCAu] & 0x1Fu) == 0) { tbl = rtw8821c_lna_gain_table_0; n = sizeof rtw8821c_lna_gain_table_0; }
    else                                    { tbl = rtw8821c_lna_gain_table_1; n = sizeof rtw8821c_lna_gain_table_1; }
    if (lna_idx >= n) return -120;
    return (int8_t)(tbl[lna_idx] - 2 * (int)vga_idx);
}

/* query_phy_status(): страница 0 — CCK, страница 1 — OFDM/HT/VHT. */
static void rtw_query_phy_status(const uint8_t *ps, hal_wifi_rx_frame_t *f) {
    uint32_t w[8];
    for (unsigned i = 0; i < 8; i++) w[i] = rtw_le32(ps + 4 * i);
    const unsigned page = ps[0] & 0xFu;
    if (page == 0) {                                       /* query_phy_status_page0() */
        uint32_t vga   = FIELD_GET32(RTW8821C_PHY_P0_VGA_MASK, w[RTW8821C_PHY_P0_VGA_W]);
        uint32_t lna_l = FIELD_GET32(RTW8821C_PHY_P0_LNA_L_MASK, w[RTW8821C_PHY_P0_LNA_L_W]);
        uint32_t lna_h = FIELD_GET32(RTW8821C_PHY_P0_LNA_H_MASK, w[RTW8821C_PHY_P0_LNA_H_W]);
        int known;
        int8_t pwr = rtw_cck_rx_pwr((lna_h << 3) | lna_l, vga, &known);
        if (known) { f->has_signal = 1; f->signal_dbm = pwr; }
        f->bw = 0;                                         /* RTW_CHANNEL_WIDTH_20 */
    } else if (page == 1) {                                /* query_phy_status_page1() */
        uint32_t rxsc = (f->rate > RTW_DESC_RATE11M && f->rate < RTW_DESC_RATEMCS0)
                      ? FIELD_GET32(RTW8821C_PHY_P1_L_RXSC_MASK, w[RTW8821C_PHY_P1_L_RXSC_W])
                      : FIELD_GET32(RTW8821C_PHY_P1_HT_RXSC_MASK, w[RTW8821C_PHY_P1_HT_RXSC_W]);
        if (rxsc >= 1 && rxsc <= 8)        f->bw = 0;      /* 20 МГц */
        else if (rxsc >= 9 && rxsc <= 12)  f->bw = 1;      /* 40 МГц */
        else if (rxsc >= 13)               f->bw = 2;      /* 80 МГц */
        else f->bw = (uint8_t)FIELD_GET32(RTW8821C_PHY_P1_RF_MODE_MASK, w[RTW8821C_PHY_P1_RF_MODE_W]);
        int pwr = (int8_t)(FIELD_GET32(RTW8821C_PHY_P1_PWDB_A_MASK, w[RTW8821C_PHY_P1_PWDB_A_W]) - 110);
        f->has_signal = 1;
        f->signal_dbm = (int8_t)(pwr < -120 ? -120 : pwr);  /* max(rx_power, min_rx_power) */
    } else {
        g_rx_stats.phy_unknown_page++;                     /* «unused phy status page» */
    }
}

/* rtw_rx_query_rx_desc(): 0 — кадр годен, иначе элемент пропускается. */
static int rtw_rx_query_desc(const uint8_t *rx_desc, hal_wifi_rx_frame_t *f, uint32_t *pkt_offset_out) {
    uint32_t w[6];
    for (unsigned i = 0; i < 6; i++) w[i] = rtw_le32(rx_desc + 4 * i);
    const uint8_t *rx_buf = rx_desc + RTW8821C_RX_PKT_DESC_SZ;

    const uint32_t pkt_len   = FIELD_GET32(RTW_RX_DESC_W0_PKT_LEN, w[0]);
    const uint32_t crc_err   = FIELD_GET32(RTW_RX_DESC_W0_CRC32, w[0]);
    const uint32_t icv_err   = FIELD_GET32(RTW_RX_DESC_W0_ICV_ERR, w[0]);
    const uint32_t drv_info  = FIELD_GET32(RTW_RX_DESC_W0_DRV_INFO_SIZE, w[0]) * 8u;
    const uint32_t enc_type  = FIELD_GET32(RTW_RX_DESC_W0_ENC_TYPE, w[0]);
    const uint32_t shift     = FIELD_GET32(RTW_RX_DESC_W0_SHIFT, w[0]);
    const uint32_t phy_st    = FIELD_GET32(RTW_RX_DESC_W0_PHYST, w[0]);
    const uint32_t swdec     = FIELD_GET32(RTW_RX_DESC_W0_SWDEC, w[0]);
    const uint32_t is_c2h    = FIELD_GET32(RTW_RX_DESC_W2_C2H, w[2]);
    const uint32_t rate      = FIELD_GET32(RTW_RX_DESC_W3_RX_RATE, w[3]);

    *f = (hal_wifi_rx_frame_t){0};
    f->len = (uint16_t)pkt_len;
    f->rate = (uint8_t)rate;
    f->crc_err = (uint8_t)crc_err;
    f->icv_err = (uint8_t)icv_err;
    f->is_c2h = (uint8_t)is_c2h;
    f->decrypted = (!swdec && enc_type != RTW_RX_DESC_ENC_NONE);
    f->cam_id = (uint8_t)FIELD_GET32(RTW_RX_DESC_W1_MACID, w[1]);
    f->ppdu_cnt = (uint8_t)FIELD_GET32(RTW_RX_DESC_W2_PPDU_CNT, w[2]);
    f->tsf_low = w[5];

    if (rate >= RTW_DESC_RATE_MAX) return -1;                         /* неизвестная скорость */
    if (drv_info != 0 && drv_info != (uint32_t)PHY_STATUS_SIZE * 8u)  /* размер drv_info (PHY status) */
        return -1;
    if (pkt_len > IEEE80211_MAX_MPDU_LEN_VHT_11454) return -1;

    *pkt_offset_out = RTW8821C_RX_PKT_DESC_SZ + drv_info + shift;
    if (is_c2h) return 0;                                             /* C2H: нагрузка с pkt_offset */

    if (pkt_len <= IEEE80211_FCS_LEN) return -1;
    if (phy_st && drv_info == 0) return -1;                           /* статус заявлен, а места нет */
    if (phy_st) rtw_query_phy_status(rx_buf + shift, f);
    return 0;
}

/* rtw_pci_dma_check(): карта нумерует приём тегом в total_pkt_size. */
static void rtw_rx_dma_check(uint32_t idx) {
    const uint16_t tag = (uint16_t)(((volatile struct rtw_rxbd *)&g_rx_ring[idx])->total_pkt_size & (RTW_RX_TAG_MAX - 1u));
    if (tag != g_rx_tag) g_rx_stats.tag_errors++;
    g_rx_tag = (uint16_t)((g_rx_tag + 1u) % RTW_RX_TAG_MAX);
}

/* rtw_pci_sync_rx_desc_device(): вернуть буфер карте. */
static void rtw_rx_rearm(uint32_t idx) {
    volatile struct rtw_rxbd *bd = (volatile struct rtw_rxbd *)&g_rx_ring[idx];
    bd->total_pkt_size = 0;
    bd->buf_size = RTW_RX_BUF_SIZE;
    bd->dma = g_rx_dma[idx];
    rtw_dma_wmb();
}

int hal_wifi_rx_poll(hal_wifi_rx_handler_t handler, void *ctx, unsigned limit) {
    if (!g_mmio || !g_rx_ready) return -1;
    g_rx_stats.polls++;

    /* rtw_pci_get_hw_rx_ring_nr(): сколько элементов карта уже заполнила. */
    const uint32_t cur_wp = FIELD_GET32(RTW_TRX_BD_HW_IDX_MASK, r32(RTW_PCI_RXBD_IDX_MPDUQ));
    if (cur_wp >= RTW_RX_RING_SIZE) { g_rx_stats.bad_hw_index++; return -2; }   /* карта не отвечает */
    uint32_t count = cur_wp >= g_rx_wp ? cur_wp - g_rx_wp : RTW_RX_RING_SIZE - (g_rx_wp - cur_wp);
    if (count > limit) count = limit;

    uint32_t cur_rp = g_rx_rp;
    unsigned done = 0;
    while (count--) {
        rtw_rx_dma_check(cur_rp);
        rtw_dma_rmb();
        const uint8_t *rx_desc = g_rx_buffers[cur_rp];
        hal_wifi_rx_frame_t f;
        uint32_t pkt_offset = 0;
        g_rx_stats.elements++;
        if (rtw_rx_query_desc(rx_desc, &f, &pkt_offset) != 0) {
            g_rx_stats.invalid++;
        } else if ((uint32_t)f.len + pkt_offset > RTW_RX_BUF_SIZE) {
            g_rx_stats.oversized++;                                    /* слишком большой кадр: пропускается */
        } else {
            f.data = rx_desc + pkt_offset;
            if (f.is_c2h)  g_rx_stats.c2h++;
            else           g_rx_stats.frames++;
            if (f.crc_err) g_rx_stats.crc_err++;
            if (f.icv_err) g_rx_stats.icv_err++;
            if (handler) handler(&f, ctx);
        }
        rtw_rx_rearm(cur_rp);
        cur_rp = (cur_rp + 1u) % RTW_RX_RING_SIZE;
        done++;
    }
    g_rx_rp = cur_rp;
    g_rx_wp = cur_rp;
    w16(RTW_PCI_RXBD_IDX_MPDUQ, (uint16_t)g_rx_rp);
    return (int)done;
}

void hal_wifi_rx_stats(hal_wifi_rx_stats_t *out) {
    if (!out) return;
    *out = g_rx_stats;
    out->rp = g_rx_rp;
    out->tag = g_rx_tag;
    out->ready = g_rx_ready;
    out->hw_idx = (g_mmio && g_rx_ready) ? FIELD_GET32(RTW_TRX_BD_HW_IDX_MASK, r32(RTW_PCI_RXBD_IDX_MPDUQ)) : 0u;
}

#ifdef RTW8821CE_TEST
void rtw8821ce_test_rx_reset(void) { g_rx_rp = g_rx_wp = 0; g_rx_tag = 0; g_rx_stats = (hal_wifi_rx_stats_t){0}; g_rx_ready = 1; }
void rtw8821ce_test_rx_set_ready(int v) { g_rx_ready = v; }
uint8_t *rtw8821ce_test_rx_buffer(uint32_t i) { return g_rx_buffers[i]; }
void rtw8821ce_test_rx_set_tag_field(uint32_t i, uint16_t tag) { g_rx_ring[i].total_pkt_size = tag; }
void rtw8821ce_test_rx_bd(uint32_t i, uint16_t *size, uint16_t *tag, uint32_t *dma) {
    *size = g_rx_ring[i].buf_size; *tag = g_rx_ring[i].total_pkt_size; *dma = g_rx_ring[i].dma;
}
void rtw8821ce_test_set_efuse_byte(unsigned off, uint8_t v) { g_efuse_log[off] = v; g_efuse_decoded = 1; }
uint32_t rtw8821ce_test_rx_dma(uint32_t i) { return g_rx_dma[i]; }
void rtw8821ce_test_rx_set_rp(uint32_t rp) { g_rx_rp = g_rx_wp = rp; }
void rtw8821ce_test_rx_set_tag(uint16_t t) { g_rx_tag = t; }
#endif

/* ======================================================================
 * Выбор канала (ширина 20 МГц): порт rtw8821c_set_channel() из rtw88.
 *
 * Порядок: set_channel_bb -> bb_swing -> rtw_set_channel_mac -> set_channel_rf
 * -> set_channel_rxdfir. Диапазоны 2,4 ГГц (1..14) и 5 ГГц.
 * Не делает: мощность передачи, калибровки, антенный путь (coex: у 8821CE
 * антенна общая с Bluetooth), ширины 40/80 МГц, режим SRRC (Китай).
 * ====================================================================== */

#include "rtw8821c_chan_defs.inc"

/* rtw_phy_read_rf(): прямое окно чтения RF (rf_base_addr). */
static uint32_t rtw_rf_read(uint32_t addr, uint32_t mask) {
    const uint32_t direct = RTW8821C_RF_BASE_A + ((addr & 0xFFu) << 2);
    mask &= RFREG_MASK;
    return (r32(direct) & mask) >> __builtin_ctz(mask);
}

/* rtw_phy_write_rf_reg_sipi(): при частичной маске — чтение-изменение-запись. */
static void rtw_write_rf(uint32_t addr, uint32_t mask, uint32_t data) {
    addr &= 0xFFu;
    mask &= RFREG_MASK;
    if (mask != RFREG_MASK) {
        const uint32_t old = rtw_rf_read(addr, RFREG_MASK);
        data = (old & ~mask) | (data << __builtin_ctz(mask));
    }
    rtw_rf_write(addr, data);
}

/* rtw8821c_switch_rf_set(): антенный переключатель радио по диапазону. */
enum { RTW_RFSET_WLG, RTW_RFSET_BTG, RTW_RFSET_WLA };
static void rtw8821c_switch_rf_set_chan(int rf_set) {
    uint32_t reg;
    rtw_set32(REG_DMEM_CTRL, BIT_WL_RST);
    rtw_set32(REG_SYS_CTRL, BIT_FEN_EN);
    reg = r32(REG_RFECTL);
    switch (rf_set) {
    case RTW_RFSET_BTG:
        reg |= B_BTG_SWITCH;
        reg &= ~(B_CTRL_SWITCH | B_WL_SWITCH | B_WLG_SWITCH | B_WLA_SWITCH);
        rtw_write32_mask(REG_ENRXCCA, MASKBYTE2, BTG_CCA);
        rtw_write32_mask(REG_ENTXCCK, MASKLWORD, BTG_LNA);
        break;
    case RTW_RFSET_WLG:
        reg |= B_WL_SWITCH | B_WLG_SWITCH;
        reg &= ~(B_BTG_SWITCH | B_CTRL_SWITCH | B_WLA_SWITCH);
        rtw_write32_mask(REG_ENRXCCA, MASKBYTE2, WLG_CCA);
        rtw_write32_mask(REG_ENTXCCK, MASKLWORD, WLG_LNA);
        break;
    default:
        reg |= B_WL_SWITCH | B_WLA_SWITCH;
        reg &= ~(B_BTG_SWITCH | B_CTRL_SWITCH | B_WLG_SWITCH);
        break;
    }
    w32(REG_RFECTL, reg);
}

/* rtw8821c_set_channel_bb(), 20 МГц. */
static void rtw8821c_set_channel_bb_chan(uint8_t channel) {
    uint32_t val32;

    if (channel <= 14) {
        rtw_write32_mask(REG_RXPSEL, BIT(28), 0x1);
        rtw_write32_mask(REG_CCK_CHECK, BIT(7), 0x0);
        rtw_write32_mask(REG_ENTXCCK, BIT(18), 0x0);
        rtw_write32_mask(REG_RXCCAMSK, 0x0000FC00u, 15);

        rtw_write32_mask(REG_TXSCALE_A, 0xf00, 0x0);
        rtw_write32_mask(REG_CLKTRK, 0x1ffe0000u, 0x96a);

        if (channel == 14) {
            rtw_write32_mask(REG_TXSF2, MASKDWORD, 0x0000b81c);
            rtw_write32_mask(REG_TXSF6, MASKLWORD, 0x0000);
            rtw_write32_mask(REG_TXFILTER, MASKDWORD, 0x00003667);
        } else {
            rtw_write32_mask(REG_TXSF2, MASKDWORD, g_phy_ch_param[0]);
            rtw_write32_mask(REG_TXSF6, MASKLWORD, g_phy_ch_param[1] & MASKLWORD);
            rtw_write32_mask(REG_TXFILTER, MASKDWORD, g_phy_ch_param[2]);
        }
    } else if (channel > 35) {
        rtw_write32_mask(REG_ENTXCCK, BIT(18), 0x1);
        rtw_write32_mask(REG_CCK_CHECK, BIT(7), 0x1);
        rtw_write32_mask(REG_RXPSEL, BIT(28), 0x0);
        rtw_write32_mask(REG_RXCCAMSK, 0x0000FC00u, 15);

        if (channel >= 36 && channel <= 64)        rtw_write32_mask(REG_TXSCALE_A, 0xf00, 0x1);
        else if (channel >= 100 && channel <= 144) rtw_write32_mask(REG_TXSCALE_A, 0xf00, 0x2);
        else if (channel >= 149)                   rtw_write32_mask(REG_TXSCALE_A, 0xf00, 0x3);

        if (channel >= 36 && channel <= 48)        rtw_write32_mask(REG_CLKTRK, 0x1ffe0000u, 0x494);
        else if (channel >= 52 && channel <= 64)   rtw_write32_mask(REG_CLKTRK, 0x1ffe0000u, 0x453);
        else if (channel >= 100 && channel <= 116) rtw_write32_mask(REG_CLKTRK, 0x1ffe0000u, 0x452);
        else if (channel >= 118 && channel <= 177) rtw_write32_mask(REG_CLKTRK, 0x1ffe0000u, 0x412);
    }

    /* RTW_CHANNEL_WIDTH_20 */
    val32 = r32(REG_ADCCLK);
    val32 &= 0xffcffc00u;
    val32 |= 0x10010000u;
    rtw_write32_mask(REG_ADCCLK, MASKDWORD, val32);
    rtw_write32_mask(REG_ADC160, BIT(30), 0x1);
}

/* rtw8821c_set_channel_bb_swing(): подстройка размаха по eFuse (0xC6 для 2,4 ГГц, 0xC7 для 5 ГГц). */
static void rtw8821c_set_channel_bb_swing_chan(uint8_t channel) {
    unsigned setting = g_efuse_log[channel <= 14 ? 0xC6u : 0xC7u];
    if (setting > 9) setting = 0;
    rtw_write32_mask(REG_TXSCALE_A, GENMASK(31, 21), rtw8821c_swing2setting[setting / 3]);
}

/* rtw_set_channel_mac(), 20 МГц, первичный подканал не нужен. */
static void rtw_set_channel_mac_chan(uint8_t channel) {
    uint8_t val8;
    uint32_t value32;

    w8(REG_DATA_SC, (uint8_t)(BIT_TXSC_20M(0) | BIT_TXSC_40M(0)));
    value32 = r32(REG_WMAC_TRXPTCL_CTL);
    value32 &= ~BIT_RFMOD;
    w32(REG_WMAC_TRXPTCL_CTL, value32);

    value32 = r32(REG_AFE_CTRL1) & ~(BIT_MAC_CLK_SEL);    /* процессор 3081 */
    value32 |= (MAC_CLK_HW_DEF_80M << BIT_SHIFT_MAC_CLK_SEL);
    w32(REG_AFE_CTRL1, value32);

    w8(REG_USTIME_TSF, MAC_CLK_SPEED);
    w8(REG_USTIME_EDCA, MAC_CLK_SPEED);

    val8 = r8(REG_CCK_CHECK);
    val8 &= (uint8_t)~BIT_CHECK_CCK_EN;
    if (channel > 35) val8 |= BIT_CHECK_CCK_EN;
    w8(REG_CCK_CHECK, val8);
}

/* rtw8821c_set_channel_rf(), 20 МГц. */
static void rtw8821c_set_channel_rf_chan(uint8_t channel, unsigned rfe_option) {
    uint32_t rf_reg18 = rtw_rf_read(0x18, RFREG_MASK);

    rf_reg18 &= ~(RF18_BAND_MASK | RF18_CHANNEL_MASK | RF18_RFSI_MASK | RF18_BW_MASK);
    rf_reg18 |= (channel <= 14 ? RF18_BAND_2G : RF18_BAND_5G);
    rf_reg18 |= (channel & RF18_CHANNEL_MASK);
    if (channel >= 100 && channel <= 140)      rf_reg18 |= RF18_RFSI_GE;
    else if (channel > 140)                    rf_reg18 |= RF18_RFSI_GT;
    rf_reg18 |= RF18_BW_20M;                   /* RTW_CHANNEL_WIDTH_20 */

    if (channel <= 14) {
        rtw8821c_switch_rf_set_chan(RTW8821C_RFE_IS_BTG(rfe_option) ? RTW_RFSET_BTG : RTW_RFSET_WLG);
        rtw_write_rf(RF_LUTDBG, BIT(6), 0x1);
        rtw_write_rf(0x64, 0xf, 0xf);
    } else {
        rtw8821c_switch_rf_set_chan(RTW_RFSET_WLA);
        rtw_write_rf(RF_LUTDBG, BIT(6), 0x0);
    }

    rtw_write_rf(0x18, RFREG_MASK, rf_reg18);

    rtw_write_rf(RF_XTALX2, BIT(19), 0);
    rtw_write_rf(RF_XTALX2, BIT(19), 1);
}

/* rtw8821c_set_channel_rxdfir(), 20 МГц. */
static void rtw8821c_set_channel_rxdfir_chan(void) {
    rtw_write32_mask(REG_ACBB0, BIT(29) | BIT(28), 0x2);
    rtw_write32_mask(REG_ACBBRXFIR, BIT(29) | BIT(28), 0x2);
    rtw_write32_mask(REG_TXDFIR, BIT(31), 0x1);
    rtw_write32_mask(REG_CHFIR, BIT(31), 0x0);
}

static int rtw_channel_valid(unsigned ch) {
    if (ch >= 1 && ch <= 14) return 1;
    if (ch >= 36 && ch <= 64) return (ch - 36) % 4 == 0;
    if (ch >= 100 && ch <= 144) return (ch - 100) % 4 == 0;
    if (ch >= 149 && ch <= 177) return (ch - 149) % 4 == 0;
    return 0;
}

int hal_wifi_set_channel(unsigned channel, hal_wifi_channel_t *out) {
    if (out) *out = (hal_wifi_channel_t){0};
    if (!g_mmio || !g_rx_ready || !g_efuse_decoded) return -1;
    if (!rtw_channel_valid(channel)) return -2;
    if (r32(REG_RXPSEL) == 0xFFFFFFFFu) return -3;             /* чип не отвечает */

    const uint8_t ch = (uint8_t)channel;
    const unsigned rfe_option = g_efuse_log[0xCAu] & 0x1Fu;
    rtw8821c_set_channel_bb_chan(ch);
    rtw8821c_set_channel_bb_swing_chan(ch);
    rtw_set_channel_mac_chan(ch);
    rtw8821c_set_channel_rf_chan(ch, rfe_option);
    rtw8821c_set_channel_rxdfir_chan();
    g_channel = ch;

    if (out) {
        out->channel = ch;
        out->band5 = (uint8_t)(ch > 14);
        out->rf18 = rtw_rf_read(0x18, RFREG_MASK);             /* читаем обратно из радио */
        out->rxpsel = r32(REG_RXPSEL);
        out->rfectl = r32(REG_RFECTL);
        out->clktrk = r32(REG_CLKTRK);
        out->cck_check = r8(REG_CCK_CHECK);
    }
    return 0;
}

unsigned hal_wifi_current_channel(void) { return g_channel; }

#ifdef RTW8821CE_TEST
void rtw8821ce_test_set_ch_param(uint32_t a, uint32_t b, uint32_t c) { g_phy_ch_param[0] = a; g_phy_ch_param[1] = b; g_phy_ch_param[2] = c; }
#endif

void hal_wifi_irq_dispatch(void) {
    if (!g_mmio) return;
    uint32_t s0 = r32(REG_HISR0);
    uint32_t s1 = r32(REG_HISR1);
    uint32_t s3 = r32(REG_HISR3);
    if (s0 != 0xFFFFFFFFu && s0) {
        w32(REG_HISR0, s0);
        g_wifi_irq_count++;
        if (s0 & 0x000000FCu) g_wifi_tx_done_count++;
        if (s0 & (1u << 10)) g_wifi_fw_event_count++;
    }
    if (s1 != 0xFFFFFFFFu && s1) {
        w32(REG_HISR1, s1);
        g_wifi_irq_count++;
    }
    if (s3 != 0xFFFFFFFFu && s3) {
        w32(REG_HISR3, s3);
        g_wifi_irq_count++;
        if (s3 & (1u << 16)) g_wifi_fw_event_count++;
    }
}

int hal_wifi_start(hal_wifi_start_status_t *out) {
    hal_wifi_init_t init;
    int rc;
    if (!out) return -1;
    *out = (hal_wifi_start_status_t){0};
    g_wifi_rings_ready = 0;
    g_wifi_fw_ready = 0;
    g_wifi_msi_ready = 0;
    g_wifi_irq_count = 0;
    g_wifi_tx_done_count = 0;
    g_wifi_fw_event_count = 0;
    out->failed_stage = 1;
    rc = hal_wifi_prepare(&init);
    if (rc != 0) return -10 + rc;
    out->present = init.present;
    out->efuse_ok = init.efuse_read;
    out->mac_valid = init.mac_valid;
    for (unsigned i = 0; i < 6; i++) out->mac[i] = init.mac[i];
    if (!init.present || !init.efuse_read || !init.mac_valid) return -11;

    out->failed_stage = 2;
    rc = rtw_card_power_on();
    if (rc != 0) return -20 + rc;
    out->card_active = 1;

    out->failed_stage = 3;
    rc = rtw_init_dma_rings(0);
    if (rc != 0) return -30 + rc;
    out->dma_rings_ready = g_wifi_rings_ready;

    out->failed_stage = 4;
    rc = rtw_firmware_download();
    if (rc != 0) {
        out->fw_fail_section = g_fw_diag.section;
        out->fw_fail_step = g_fw_diag.step;
        out->fw_fail_sub = g_fw_diag.sub;
        out->fw_fail_offset = g_fw_diag.offset;
        out->fw_reg_fifopage2 = g_fw_diag.fifopage2;
        out->fw_bd_psb_len = g_fw_diag.psb_len;
        out->fw_reg_ddma = g_fw_diag.ddma;
        out->fw_reg_mcufw = g_fw_diag.mcufw;
        out->fw_reg_dbg7 = g_fw_diag.dbg7;
        out->fw_reg_bcn_work = g_fw_diag.bcn_work;
        return -40 + rc;
    }
    out->firmware_downloaded = 1;
    out->firmware_ready = g_wifi_fw_ready;

    out->failed_stage = 5;
    /* rtw88 performs HCI setup after firmware boot: reset TX/RX descriptors,
       program bases/counts again, then reset the PCIe TRx DMA interface. */
    rc = rtw_init_dma_rings(1);
    if (rc != 0) return -50 + rc;
    out->dma_rings_ready = g_wifi_rings_ready;
    out->mac_domain_ready = 0;
    out->rx_path_ready = 0;

    /* rtw_mac_init(): после прошивки и до phy_set_param, как в rtw_power_on(). */
    out->failed_stage = 6;
    rc = rtw_mac_init();
    out->mac_error = rc;
    out->mac_rsvd_boundary = g_fifo.rsvd_boundary;
    out->mac_pubq_pages = g_fifo.pubq_pages;
    out->mac_h2cq_addr = g_fifo.rsvd_h2cq_addr;
    out->mac_reg_cr = r16(REG_CR);
    out->mac_reg_txdma_map = r16(REG_TXDMA_PQ_MAP);
    out->mac_reg_llt = r32(REG_AUTO_LLT_V1);
    out->mac_reg_rcr = r32(REG_RCR);
    if (rc != 0) return -60 + rc;
    out->mac_domain_ready = 1;

    out->failed_stage = 7;
    rc = rtw_phy_set_param(out);
    out->phy_error = rc;
    if (rc != 0) return -70 + rc;
    out->bb_domain_ready = 1;
    out->rf_domain_powered = 1;
    out->phy_tables_ready = 1;

    /* MSI необязателен: драйвер работает опросом, а ядро пока не умеет
     * принимать MSI (нет Local APIC, x86_64_apic_msi_prepare нигде не
     * определена). Сбой MSI не прерывает запуск: причина уходит в статус,
     * а прерывания карты остаются замаскированными, чтобы не было шторма INTx. */
    /* Кольца, питание, прошивка, MAC и PHY готовы: приём кадров опросом доступен. */
    g_rx_ready = 1;
    out->rx_path_ready = 1;

    out->failed_stage = 8;
    rc = rtw_enable_msi();
    out->msi_error = rc;
    out->msi_ready = (rc == 0) ? g_wifi_msi_ready : 0;
    if (out->msi_ready) {
        /* No data-plane interrupt is enabled yet: TX completion and RX polling
           need live queue consumers. Keep only firmware-command/H2C notifications. */
        w32(REG_HIMR0, (1u << 10));
        w32(REG_HIMR1, 0);
        w32(REG_HIMR3, (1u << 16));
    } else {
        w32(REG_HIMR0, 0);
        w32(REG_HIMR1, 0);
        w32(REG_HIMR3, 0);
    }

    out->irq_count = g_wifi_irq_count;
    out->tx_done_count = g_wifi_tx_done_count;
    out->fw_event_count = g_wifi_fw_event_count;
    out->failed_stage = 0;
    return 0;
}
