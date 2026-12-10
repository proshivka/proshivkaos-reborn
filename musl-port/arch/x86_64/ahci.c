/* arch/x86_64/ahci.c — драйвер SATA AHCI (опрос, без прерываний) для x86_64.
 * Реализует hal/hal_blk.h на чипсете Q35 (ich9-ahci) и реальном железе с AHCI.
 */
#include "hal_blk.h"
#include "pci.h"
#include <stddef.h>
#include <stdint.h>

extern uint64_t       x86_64_virt_to_phys(const void *v);
extern volatile void *x86_64_map_mmio(uint64_t phys, size_t size);

#define AHCI_GHC      0x04
#define AHCI_PI       0x0C
#define AHCI_PORT_OFF 0x100
#define AHCI_PORT_SZ  0x80

#define PORT_CLB      0x00
#define PORT_CLBU     0x04
#define PORT_FB       0x08
#define PORT_FBU      0x0C
#define PORT_IS       0x10
#define PORT_CMD      0x18
#define PORT_TFD      0x20
#define PORT_SIG      0x24
#define PORT_SSTS     0x28
#define PORT_SERR     0x30
#define PORT_CI       0x38

#define PORT_CMD_ST   (1u << 0)
#define PORT_CMD_FRE  (1u << 4)
#define PORT_CMD_FR   (1u << 14)
#define PORT_CMD_CR   (1u << 15)

#define SATA_SIG_ATA  0x00000101u

#define ATA_CMD_READ_DMA_EXT   0x25
#define ATA_CMD_WRITE_DMA_EXT  0x35
#define ATA_CMD_FLUSH_EXT      0xEA
#define ATA_CMD_IDENTIFY       0xEC

typedef struct __attribute__((packed)) {
    uint16_t flags;
    uint16_t prdtl;
    uint32_t prdbc;
    uint32_t ctba;
    uint32_t ctbau;
    uint32_t rsv[4];
} ahci_cmd_hdr_t;

typedef struct __attribute__((packed)) {
    uint32_t dba;
    uint32_t dbau;
    uint32_t rsv;
    uint32_t dbc;
} ahci_prdt_t;

typedef struct __attribute__((packed)) {
    uint8_t     cfis[64];
    uint8_t     acmd[16];
    uint8_t     rsv[48];
    ahci_prdt_t prdt[1];
} ahci_cmd_tbl_t;

#define AHCI_DMA_SECTORS 16u
#define AHCI_DMA_BYTES   (AHCI_DMA_SECTORS * HAL_BLK_SECTOR)

static ahci_cmd_hdr_t g_cmd_list[32] __attribute__((aligned(1024)));
static uint8_t        g_fis_rx[256]  __attribute__((aligned(256)));
static ahci_cmd_tbl_t g_cmd_tbl      __attribute__((aligned(128)));
static uint8_t        g_dma_buf[AHCI_DMA_BYTES] __attribute__((aligned(4096)));

static volatile uint8_t *g_abar = 0;
static volatile uint8_t *g_port = 0;
static uint64_t          g_sectors = 0;
static int               g_inited = 0;

static inline uint32_t r32(volatile uint8_t *base, uint32_t off) {
    return *(volatile uint32_t *)(base + off);
}

static inline void w32(volatile uint8_t *base, uint32_t off, uint32_t v) {
    *(volatile uint32_t *)(base + off) = v;
}

static void port_stop(volatile uint8_t *p) {
    uint32_t cmd = r32(p, PORT_CMD);
    cmd &= ~(PORT_CMD_ST | PORT_CMD_FRE);
    w32(p, PORT_CMD, cmd);
    for (int i = 0; i < 1000000; i++) {
        uint32_t c = r32(p, PORT_CMD);
        if (!(c & (PORT_CMD_FR | PORT_CMD_CR))) break;
    }
}

static void port_start(volatile uint8_t *p) {
    for (int i = 0; i < 1000000; i++) {
        if (!(r32(p, PORT_CMD) & PORT_CMD_CR)) break;
    }
    uint32_t cmd = r32(p, PORT_CMD);
    cmd |= PORT_CMD_FRE | PORT_CMD_ST;
    w32(p, PORT_CMD, cmd);
}

static int ahci_exec(uint8_t ata_cmd, uint64_t lba, uint16_t count, int write, uint32_t bytes) {
    for (int i = 0; i < 1000000; i++) {
        if (!(r32(g_port, PORT_TFD) & 0x88u)) break; /* BSY | DRQ */
    }
    if (r32(g_port, PORT_TFD) & 0x88u) return -1;

    w32(g_port, PORT_IS, 0xFFFFFFFFu);

    ahci_cmd_hdr_t *hdr = &g_cmd_list[0];
    for (size_t i = 0; i < sizeof(*hdr); i++) ((uint8_t *)hdr)[i] = 0;
    hdr->flags = 5u | (write ? (1u << 6) : 0u); /* 5 DWORDs H2D FIS */
    hdr->prdtl = bytes ? 1u : 0u;

    for (size_t i = 0; i < sizeof(g_cmd_tbl); i++) ((uint8_t *)&g_cmd_tbl)[i] = 0;
    if (bytes) {
        uint64_t dphys = x86_64_virt_to_phys(g_dma_buf);
        g_cmd_tbl.prdt[0].dba  = (uint32_t)dphys;
        g_cmd_tbl.prdt[0].dbau = (uint32_t)(dphys >> 32);
        g_cmd_tbl.prdt[0].dbc  = bytes - 1u;
    }

    uint64_t tphys = x86_64_virt_to_phys(&g_cmd_tbl);
    hdr->ctba  = (uint32_t)tphys;
    hdr->ctbau = (uint32_t)(tphys >> 32);

    uint8_t *fis = g_cmd_tbl.cfis;
    fis[0]  = 0x27; /* FIS_TYPE_REG_H2D */
    fis[1]  = 0x80; /* Command bit */
    fis[2]  = ata_cmd;
    fis[4]  = (uint8_t)(lba);
    fis[5]  = (uint8_t)(lba >> 8);
    fis[6]  = (uint8_t)(lba >> 16);
    fis[7]  = 0x40; /* LBA mode */
    fis[8]  = (uint8_t)(lba >> 24);
    fis[9]  = (uint8_t)(lba >> 32);
    fis[10] = (uint8_t)(lba >> 40);
    fis[12] = (uint8_t)(count);
    fis[13] = (uint8_t)(count >> 8);

    w32(g_port, PORT_CI, 1u);

    for (int i = 0; i < 5000000; i++) {
        uint32_t ci = r32(g_port, PORT_CI);
        uint32_t is = r32(g_port, PORT_IS);
        if (is & (1u << 30)) return -1; /* Task File Error */
        if (!(ci & 1u)) {
            if (r32(g_port, PORT_TFD) & 0x01u) return -1;
            return 0;
        }
    }
    return -1;
}

int hal_blk_init(void) {
    if (g_inited) return g_sectors > 0;
    g_inited = 1;

    pci_addr_t addr;
    if (pci_find_class_all(0x01, 0x06, 0x01, &addr, 1) <= 0)
        return 0;

    uint32_t cmd = pci_config_read32(addr.bus, addr.dev, addr.func, 0x04);
    pci_config_write32(addr.bus, addr.dev, addr.func, 0x04, cmd | 0x06u); /* MEM + BME */

    uint32_t bar5 = pci_config_read32(addr.bus, addr.dev, addr.func, 0x24) & ~0xFFFu;
    if (!bar5) return 0;

    g_abar = (volatile uint8_t *)x86_64_map_mmio((uint64_t)bar5, 0x2000u);
    if (!g_abar) return 0;

    w32(g_abar, AHCI_GHC, r32(g_abar, AHCI_GHC) | (1u << 31)); /* AE */

    uint32_t pi = r32(g_abar, AHCI_PI);
    volatile uint8_t *fallback_port = 0;
    uint64_t fallback_sectors = 0;

    for (int i = 0; i < 32; i++) {
        if (!(pi & (1u << i))) continue;
        volatile uint8_t *p = g_abar + AHCI_PORT_OFF + (uint32_t)i * AHCI_PORT_SZ;
        uint32_t ssts = r32(p, PORT_SSTS);
        if ((ssts & 0x0Fu) != 3u) continue;
        if (r32(p, PORT_SIG) != SATA_SIG_ATA) continue;

        port_stop(p);
        w32(p, PORT_SERR, 0xFFFFFFFFu);
        w32(p, PORT_IS,   0xFFFFFFFFu);

        uint64_t clb = x86_64_virt_to_phys(g_cmd_list);
        uint64_t fb  = x86_64_virt_to_phys(g_fis_rx);
        w32(p, PORT_CLB,  (uint32_t)clb);
        w32(p, PORT_CLBU, (uint32_t)(clb >> 32));
        w32(p, PORT_FB,   (uint32_t)fb);
        w32(p, PORT_FBU,  (uint32_t)(fb >> 32));

        port_start(p);
        g_port = p;

        if (ahci_exec(ATA_CMD_IDENTIFY, 0, 0, 0, HAL_BLK_SECTOR) == 0) {
            const uint16_t *id = (const uint16_t *)g_dma_buf;
            uint64_t lba48 = (uint64_t)id[100] |
                             ((uint64_t)id[101] << 16) |
                             ((uint64_t)id[102] << 32) |
                             ((uint64_t)id[103] << 48);
            uint32_t lba28 = (uint32_t)id[60] | ((uint32_t)id[61] << 16);
            uint64_t secs = lba48 ? lba48 : (uint64_t)lba28;
            if (secs > 0) {
                /* Предпочитаем диск с BFSP или чистый (нулевой) сектор 0,
                 * чтобы не выбрать загрузочный FAT ESP в QEMU (port 0). */
                int is_bfsp_or_blank = 0;
                if (ahci_exec(ATA_CMD_READ_DMA_EXT, 0, 1, 0, HAL_BLK_SECTOR) == 0) {
                    uint32_t magic = (uint32_t)g_dma_buf[0] |
                                     ((uint32_t)g_dma_buf[1] << 8) |
                                     ((uint32_t)g_dma_buf[2] << 16) |
                                     ((uint32_t)g_dma_buf[3] << 24);
                    if (magic == 0x50534642u) {
                        is_bfsp_or_blank = 1;
                    } else {
                        is_bfsp_or_blank = 1;
                        for (size_t k = 0; k < HAL_BLK_SECTOR; k++) {
                            if (g_dma_buf[k] != 0) { is_bfsp_or_blank = 0; break; }
                        }
                    }
                }
                if (is_bfsp_or_blank) {
                    g_sectors = secs;
                    return 1;
                }
                if (!fallback_port) {
                    fallback_port = p;
                    fallback_sectors = secs;
                }
            }
        }
        g_port = 0;
    }

    if (fallback_port) {
        g_port = fallback_port;
        g_sectors = fallback_sectors;
        return 1;
    }
    return 0;
}

uint64_t hal_blk_sectors(void) {
    return g_sectors;
}

int hal_blk_read(uint64_t lba, uint32_t count, void *buf) {
    if (!g_port || !buf) return -1;
    if (count == 0) return 0;
    if (lba + count > g_sectors) return -1;

    uint8_t *dst = (uint8_t *)buf;
    uint32_t left = count;
    while (left > 0) {
        uint32_t n = left > AHCI_DMA_SECTORS ? AHCI_DMA_SECTORS : left;
        uint32_t bytes = n * HAL_BLK_SECTOR;
        if (ahci_exec(ATA_CMD_READ_DMA_EXT, lba, (uint16_t)n, 0, bytes) != 0)
            return -1;
        for (uint32_t i = 0; i < bytes; i++) dst[i] = g_dma_buf[i];
        dst  += bytes;
        lba  += n;
        left -= n;
    }
    return 0;
}

int hal_blk_write(uint64_t lba, uint32_t count, const void *buf) {
    if (!g_port || !buf) return -1;
    if (count == 0) return 0;
    if (lba + count > g_sectors) return -1;

    const uint8_t *src = (const uint8_t *)buf;
    uint32_t left = count;
    while (left > 0) {
        uint32_t n = left > AHCI_DMA_SECTORS ? AHCI_DMA_SECTORS : left;
        uint32_t bytes = n * HAL_BLK_SECTOR;
        for (uint32_t i = 0; i < bytes; i++) g_dma_buf[i] = src[i];
        if (ahci_exec(ATA_CMD_WRITE_DMA_EXT, lba, (uint16_t)n, 1, bytes) != 0)
            return -1;
        src  += bytes;
        lba  += n;
        left -= n;
    }
    return 0;
}

int hal_blk_flush(void) {
    if (!g_port) return -1;
    return ahci_exec(ATA_CMD_FLUSH_EXT, 0, 0, 0, 0);
}
