/* tools/rtw8821ce_test.c — хостовый тест этапа 1 драйвера RTL8821CE
 * (arch/x86_64/rtw8821ce.c): поддельное PCI-пространство и «регистры» в памяти. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include "hal_wifi_probe.h"
#include "rtw8821c_hw_vectors.inc"

extern void rtw8821ce_test_txdesc(uint8_t *desc, uint32_t payload_len);
extern uint32_t rtw8821ce_test_load_tables(unsigned cut, unsigned pkg, unsigned rfe_full);
extern int rtw8821ce_test_phy_set_param(const uint8_t *efuse_log, int decoded,
                                        hal_wifi_start_status_t *st);
extern uint32_t rtw8821ce_test_ch_param(unsigned i);
extern void rtw8821ce_test_cfg_bb(uint32_t addr, uint32_t data);
extern void rtw8821ce_test_cfg_rf(uint32_t addr, uint32_t data);

/* Журнал записей в регистры и пауз (width 0 = пауза в мкс), его пишет драйвер
 * в тестовой сборке. Эталоны — tools/gen_rtw8821c_phy_vectors.py. */
#define LOG_MAX 20000u
static struct { unsigned w; uint32_t a, v; } g_log[LOG_MAX];
static unsigned g_log_n;
static void mock_track(unsigned width, uint32_t off, uint32_t val);
void rtw8821ce_test_log(unsigned width, uint32_t off, uint32_t val) {
    mock_track(width, off, val);
    if (g_log_n < LOG_MAX) { g_log[g_log_n].w = width; g_log[g_log_n].a = off; g_log[g_log_n].v = val; }
    g_log_n++;
}
/* ---- Имитация оборудования для загрузки прошивки (стадия 4) ---- */
static uint8_t g_regs[0x4000] __attribute__((aligned(16)));   /* определён ниже */
extern int rtw8821ce_test_decode_efuse(const uint8_t *phy, uint8_t *log);
extern int rtw8821ce_test_read_physical_efuse(uint8_t *phy_out);
extern int rtw8821ce_test_card_power_on(void);
extern void rtw8821ce_test_rx_reset(void);
extern void rtw8821ce_test_rx_set_ready(int v);
extern uint8_t *rtw8821ce_test_rx_buffer(uint32_t i);
extern void rtw8821ce_test_rx_set_tag_field(uint32_t i, uint16_t tag);
extern void rtw8821ce_test_rx_bd(uint32_t i, uint16_t *size, uint16_t *tag, uint32_t *dma);
extern void rtw8821ce_test_set_efuse_byte(unsigned off, uint8_t v);
extern uint32_t rtw8821ce_test_rx_dma(uint32_t i);
extern void rtw8821ce_test_rx_set_rp(uint32_t rp);
extern void rtw8821ce_test_rx_set_tag(uint16_t t);
extern void rtw8821ce_test_set_ch_param(uint32_t a, uint32_t b, uint32_t c);
extern int rtw8821ce_test_mac_init(void);
extern void rtw8821ce_test_fifo(uint16_t *boundary, uint16_t *pubq, uint16_t *h2cq, uint16_t *drv);
extern int rtw8821ce_test_init_rings(int after_fw);
extern int rtw8821ce_test_enable_msi(uint8_t bus, uint8_t dev, uint8_t func, int *ready);
extern void rtw8821ce_test_irq_counts(uint32_t *irq, uint32_t *tx, uint32_t *fw);
extern void rtw8821ce_test_rx_ring(uint32_t i, uint16_t *buf_size, uint32_t *dma);
extern unsigned rtw8821ce_test_tx_ring_size(void);
extern unsigned rtw8821ce_test_rx_ring_size(void);
extern unsigned rtw8821ce_test_rx_buf_size(void);
extern void rtw8821ce_test_dirty_rings(void);
extern int rtw8821ce_test_tx_rings_zero(void);
extern int rtw8821ce_test_firmware_download(void);
extern void rtw8821ce_test_fw_diag(uint8_t *section, uint8_t *step, int8_t *sub, uint32_t *offset);
/* Физические адреса для DMA выдаются ПО ПОРЯДКУ вызовов (выровненные, ниже 4 ГиБ);
 * можно вызвать сбой (адрес выше 4 ГиБ) или невыровненный адрес на заданном вызове. */
static struct { unsigned calls, fail_at, misalign_at; } vp;
static uint64_t vp_addr(unsigned k) { return 0x20000000ull + (uint64_t)k * 0x10000ull; }
uint64_t x86_64_virt_to_phys(const void *p) {
    (void)p;
    unsigned k = vp.calls++;
    if (vp.fail_at && k + 1 == vp.fail_at) return 0x180000000ull;
    if (vp.misalign_at && k + 1 == vp.misalign_at) return vp_addr(k) + 4;
    return vp_addr(k);
}

/* Подготовка MSI: контроллер прерываний подменён. */
static struct { int rc; uint8_t id; unsigned calls; uint8_t vector; } apic;
int x86_64_apic_msi_prepare(uint8_t vector, uint8_t *apic_id) {
    apic.calls++; apic.vector = vector; *apic_id = apic.id;
    return apic.rc;
}

static struct {
    int active;
    int bcn_valid;         /* FIFOPAGE_CTRL_2 бит 15 читается как 1 */
    int sts_always;        /* бит ошибки суммы DDMA всегда 1 (битая прошивка) */
    int ddma_busy;         /* OWN в DDMA_CH0CTRL читается как 1 всегда */
    int ddma_stuck;        /* OWN остаётся 1 после запуска копирования */
    int hide_chksum_ok;    /* MCUFW_CTRL читается без битов IMEM/DMEM_CHKSUM_OK */
    int fw_boot;           /* прошивка поднимает FW_INIT_RDY */
    uint32_t total[3];     /* длины секций вместе с контрольными 8 байтами */
    int sec;               /* текущая секция, -1 до первой */
    uint32_t acc;          /* сколько байт секции уже передано */
    unsigned chunks[3];
    unsigned cont_bad;     /* кусков с неверным битом CHKSUM_CONT */
    uint32_t sa[64], da[64];
    unsigned n_sa, n_da;
} mk;

/* Имитация питания и eFuse: правила чтения те же, что в tools/gen_rtw8821c_hw_vectors.py. */
static struct {
    int pw_active, pw_no_ready, pw_stuck_on, pw_dead_at_end;
    unsigned pw_writes;                 /* записей по 8 бит с начала сценария */
    int rf_mock;                        /* запись по SIPI меняет значение в окне прямого чтения RF */
    int mac_active, llt_stuck, h2c_busy;   /* самоочистка AUTO_LLT; сбой LLT; очередь H2C не пуста */
    int ef_active, ef_never_ready;
    uint8_t ef_phy[512];
} ch;

/* Как настоящий DDMA: бит ошибки суммы 1, пока секция передана не целиком, и 0,
 * когда накопленная длина сравнялась с длиной секции. */
static int fw_mock_read(unsigned width, uint32_t off, uint32_t *val) {
    if (!mk.active) return 0;
    if (width == 32 && off == 0x1208) {
        uint32_t v; memcpy(&v, g_regs + off, 4);
        v &= ~(1u << 31);                                       /* OWN сразу сброшен */
        if (mk.ddma_busy || (mk.ddma_stuck && mk.acc > 0)) v |= (1u << 31);
        int sts = mk.sts_always ? 1 : (mk.sec >= 0 && mk.sec < 3 && mk.acc != mk.total[mk.sec]);
        *val = sts ? (v | (1u << 27)) : (v & ~(1u << 27));
        return 1;
    }
    if (width == 16 && off == 0x204) {
        uint16_t v; memcpy(&v, g_regs + off, 2);
        *val = mk.bcn_valid ? (uint16_t)(v | 0x8000u) : (uint16_t)(v & ~0x8000u);
        return 1;
    }
    if (width == 16 && off == 0x80) {
        uint16_t v; memcpy(&v, g_regs + off, 2);
        if (mk.hide_chksum_ok) v &= (uint16_t)~0x0050u;
        *val = mk.fw_boot ? (uint16_t)(v | 0x8000u) : v;
        return 1;
    }
    return 0;
}
static int fw_mock_read(unsigned width, uint32_t off, uint32_t *val);
int rtw8821ce_test_read(unsigned width, uint32_t off, uint32_t *val) {
    if (ch.pw_active && width == 8) {
        if (off == 0x0005) {
            if (ch.pw_dead_at_end && ch.pw_writes >= 16) { *val = 0xFF; return 1; }
            uint8_t v = g_regs[off];
            if (!ch.pw_stuck_on) v &= (uint8_t)~0x01u;     /* бит ON/OFF MAC сбрасывается сам */
            *val = v;
            return 1;
        }
        if (off == 0x0006) {
            uint8_t v = g_regs[off];
            if (!ch.pw_no_ready) v |= 0x02u;               /* питание готово */
            *val = v;
            return 1;
        }
    }
    if (ch.mac_active) {
        /* AUTO_LLT_V1: бит 0 сбрасывается сам (как в правилах tools/gen_rtw8821c_hw_vectors.py) */
        if (off == V_REG_AUTO_LLT_V1 && (width == 8 || width == 16 || width == 32)) {
            uint32_t v = 0; memcpy(&v, g_regs + off, width / 8);
            if (!ch.llt_stuck) v &= ~1u;
            *val = v; return 1;
        }
        if (ch.h2c_busy && width == 32 && off == V_REG_H2C_PKT_WRITEADDR) { *val = 0x100; return 1; }
    }
    if (ch.ef_active && width == 32 && off == 0x30) {
        uint32_t v; memcpy(&v, g_regs + off, 4);
        unsigned a = (v >> 8) & 0x3FFu;
        v &= ~0xFFu;
        if (ch.ef_never_ready) v &= ~(1u << 31);
        else v |= (1u << 31) | (a < 512 ? ch.ef_phy[a] : 0xFFu);
        *val = v;
        return 1;
    }
    return fw_mock_read(width, off, val);
}
static void mock_track(unsigned width, uint32_t off, uint32_t val) {
    if (ch.pw_active && width == 8) ch.pw_writes++;
    if (ch.rf_mock && width == 32 && off == 0xC90) {          /* радио приняло значение */
        uint32_t d_ = val & 0xFFFFFu;
        memcpy(g_regs + V_RF_BASE_A + 4u * ((val >> 20) & 0xFFu), &d_, 4);
    }
    if (!mk.active || width != 32) return;
    if (off == 0x1200 && mk.n_sa < 64) mk.sa[mk.n_sa++] = val;
    if (off == 0x1204 && mk.n_da < 64) mk.da[mk.n_da++] = val;
    if (off != 0x1208) return;
    if ((val & (1u << 25)) && !(val & (1u << 31))) {            /* сброс суммы = начало секции */
        mk.sec++; mk.acc = 0;
    } else if (val & (1u << 31)) {                              /* запуск копирования */
        int cont = (val & (1u << 24)) != 0;
        if (cont == (mk.acc == 0)) mk.cont_bad++;               /* CONT только у НЕ первого куска */
        if (mk.sec >= 0 && mk.sec < 3) mk.chunks[mk.sec]++;
        mk.acc += val & 0x3FFFFu;
    }
}
static uint32_t chunks_of(uint32_t n) { return (n + 4095u) / 4096u; }
/* Копирование в буфер приёма; источник может отсутствовать (кадр без PHY-статуса или тела). */
__attribute__((noinline)) static void rx_copy(uint8_t *dst, const uint8_t *src, size_t n) {
    if (src && n) memcpy(dst, src, n);
}
/* Кодировщик физической eFuse (формат из rtw88 efuse.c): заголовок из 1 байта
 * (блок < 16) или из 2 байт; слова с нулевым битом word_en присутствуют. Одновременно
 * обновляет ожидаемую логическую карту exp (только в пределах 512 байт). */
static void efuse_put(uint8_t *phy, unsigned *p, uint8_t *exp, unsigned blk, unsigned en,
                      const uint8_t *data) {
    if (blk < 16 && en != 0xF) {
        phy[(*p)++] = (uint8_t)((blk << 4) | en);
    } else {
        phy[(*p)++] = (uint8_t)(((blk & 7u) << 5) | 0x0F);
        phy[(*p)++] = (uint8_t)(((blk >> 3) << 4) | en);
    }
    for (unsigned w = 0; w < 4; w++) {
        if (en & (1u << w)) continue;
        phy[(*p)++] = data[0];
        phy[(*p)++] = data[1];
        if (blk * 8 + w * 2 + 1 < 512) { exp[blk * 8 + w * 2] = data[0]; exp[blk * 8 + w * 2 + 1] = data[1]; }
        data += 2;
    }
}
static uint32_t log_hash(void) {
    uint32_t h = 2166136261u;
    for (unsigned i = 0; i < g_log_n; i++) {
        uint32_t x[3] = { g_log[i].w, g_log[i].a, g_log[i].v };
        for (int k = 0; k < 3; k++)
            for (int b = 0; b < 4; b++) { h ^= (x[k] >> (8 * b)) & 0xFFu; h *= 16777619u; }
    }
    return h;
}
#include "rtw8821c_phy_vectors.inc"

/* ---- заглушки PCI и MMIO ---- */
static uint32_t g_cfg[64];            /* config space одного устройства, dword'ами */
static int      g_present;
static uint16_t g_present_id;
static uint8_t  g_regs[0x4000] __attribute__((aligned(16)));
static int      g_map_fail;
static int      g_map_calls;
static uint32_t g_last_cmd_write;

int pci_find_device(uint16_t vendor, uint16_t device, uint8_t *b, uint8_t *d, uint8_t *f) {
    if (!g_present || vendor != 0x10EC || device != g_present_id) return 0;
    *b = 2; *d = 0; *f = 0;
    return 1;
}
uint32_t pci_config_read32(uint8_t b, uint8_t d, uint8_t f, uint8_t off) {
    (void)b; (void)d; (void)f;
    return g_cfg[off / 4];
}
void pci_config_write32(uint8_t b, uint8_t d, uint8_t f, uint8_t off, uint32_t v) {
    (void)b; (void)d; (void)f;
    if (off == 0x04) {
        /* Как в железе: Command (младшие 16 бит) пишется, Status (старшие) —
         * только чтение / сброс единицей, нулевая запись его не меняет. */
        g_last_cmd_write = v;
        g_cfg[1] = (g_cfg[1] & 0xFFFF0000u) | (v & 0xFFFFu);
        return;
    }
    g_cfg[off / 4] = v;
}
uint64_t pci_read_bar64(uint8_t b, uint8_t d, uint8_t f, int idx) {
    (void)b; (void)d; (void)f;
    uint32_t lo = g_cfg[(0x10 + idx * 4) / 4];
    uint64_t a = lo & 0xFFFFFFF0u;
    if (((lo >> 1) & 3) == 2) a |= (uint64_t)g_cfg[(0x10 + idx * 4) / 4 + 1] << 32;
    return a;
}
volatile void *x86_64_map_mmio(uint64_t phys, size_t size) {
    (void)phys; (void)size;
    g_map_calls++;
    return g_map_fail ? NULL : (volatile void *)g_regs;
}

static void put_sys_cfg1(uint32_t v) { memcpy(g_regs + 0xF0, &v, 4); }

/* Типовая карта: Command без Memory Space, есть список capability с PM в D0,
 * BAR2 — 64-битная память по адресу 0x1_2345_0000. */
static void setup_card(uint16_t id) {
    memset(g_cfg, 0, sizeof g_cfg);
    memset(g_regs, 0, sizeof g_regs);
    g_present = 1; g_present_id = id; g_map_fail = 0; g_map_calls = 0; g_last_cmd_write = 0;
    g_cfg[0x00 / 4] = ((uint32_t)id << 16) | 0x10EC;
    g_cfg[0x04 / 4] = (0x0010u << 16) | 0x0404u;   /* Status: cap list; Command: INTx off + bus master */
    g_cfg[0x34 / 4] = 0x40;                        /* список capability с 0x40 */
    g_cfg[0x40 / 4] = (0x50u << 8) | 0x01;         /* PM cap, дальше 0x50 */
    g_cfg[0x44 / 4] = 0x0;                         /* PMCSR: D0 */
    g_cfg[0x50 / 4] = (0x00u << 8) | 0x05;         /* MSI, конец списка */
    g_cfg[0x18 / 4] = 0x23450004u;                 /* BAR2: mem, 64 бит, 0x1_2345_0000 */
    g_cfg[0x1C / 4] = 0x1;
}

int main(void) {
    hal_wifi_probe_t p;
    hal_wifi_fw_info_t fw;
    uint8_t txdesc[48];

    /* Firmware parser: the supplied RTL8821C image has three bounded sections. */
    assert(hal_wifi_firmware_info(&fw) == 0);
    assert(fw.signature == 0x8821u && fw.version == 24u);
    assert(fw.image_size == 139472u);
    assert(fw.dmem_addr == 0x00200000u && fw.dmem_size == 31976u);
    assert(fw.imem_addr == 0x00030000u && fw.imem_size == 63240u);
    assert(fw.emem_addr == 0x00100000u && fw.emem_size == 44168u);

    /* 8821C firmware TX descriptor: 48 bytes and XOR checksum in W7. */
    memset(txdesc, 0xA5, sizeof txdesc);
    rtw8821ce_test_txdesc(txdesc, 0x1234u);
    uint32_t w0 = (uint32_t)txdesc[0] | ((uint32_t)txdesc[1] << 8) |
                  ((uint32_t)txdesc[2] << 16) | ((uint32_t)txdesc[3] << 24);
    uint32_t w1 = (uint32_t)txdesc[4] | ((uint32_t)txdesc[5] << 8) |
                  ((uint32_t)txdesc[6] << 16) | ((uint32_t)txdesc[7] << 24);
    uint32_t w8 = (uint32_t)txdesc[32] | ((uint32_t)txdesc[33] << 8) |
                  ((uint32_t)txdesc[34] << 16) | ((uint32_t)txdesc[35] << 24);
    uint16_t desc_xor = 0;
    for (unsigned i = 0; i < 16; i++)
        desc_xor ^= (uint16_t)txdesc[i * 2u] | ((uint16_t)txdesc[i * 2u + 1u] << 8);
    assert(w0 == (0x1234u | (48u << 16) | (1u << 26) | (1u << 31)));
    assert(w1 == (16u << 8));
    assert(w8 == (1u << 15));
    assert(desc_xor == 0);
    assert(txdesc[30] == 0 && txdesc[31] == 0);

    /* 1. Устройства нет. */
    memset(&p, 0xAA, sizeof p);
    g_present = 0;
    assert(hal_wifi_probe(&p) == 0);
    assert(p.found == 0 && p.regs_ok == 0 && p.mapped == 0);

    /* 2. Нормальная карта 10ec:c821. cut=B(1), vendor=2, MP, 1T1R, LDO. */
    setup_card(0xC821);
    put_sys_cfg1((1u << 12) | (2u << 16) | (1u << 24));
    assert(hal_wifi_probe(&p) == 0);
    assert(p.found && p.bus == 2 && p.dev == 0 && p.func == 0 && p.device_id == 0xC821);
    assert(p.pci_cmd == 0x0404 && p.mem_enabled_by_us == 1);
    /* Memory Space включён, остальные биты Command сохранены, Status не писали. */
    assert(g_last_cmd_write == (0x0404u | 0x2u));
    assert(p.pm_state == 0);
    assert(p.bar_is_mem && p.bar2 == 0x123450000ull);   /* 0x1_2345_0000 */
    assert(p.mapped && p.regs_ok);
    assert(p.sys_cfg1 == ((1u << 12) | (2u << 16) | (1u << 24)));
    assert(p.cut == 1 && p.vendor == 2 && p.mp_chip == 1 && p.rf_2t2r == 0 && p.ldo == 1);

    /* 3. Второй вызов: Memory Space уже включён — повторно не пишем, MMIO не
     *    отображаем заново. */
    g_last_cmd_write = 0;
    int calls = g_map_calls;
    assert(hal_wifi_probe(&p) == 0);
    assert(p.mem_enabled_by_us == 0 && g_last_cmd_write == 0);
    assert(g_map_calls == calls);

    /* 4. Вариант 10ec:b821, 2T2R, тестовый чип (бит RTL_ID = 1). */
    setup_card(0xB821);
    g_cfg[0x04 / 4] = 0x0406u;                    /* Memory Space уже включён */
    put_sys_cfg1((1u << 27) | (1u << 23));
    assert(hal_wifi_probe(&p) == 0);
    assert(p.found && p.device_id == 0xB821 && p.mem_enabled_by_us == 0);
    assert(p.rf_2t2r == 1 && p.mp_chip == 0 && p.cut == 0 && p.ldo == 0);

    /* 5. Чип «молчит» (D3hot): регистры читаются как 0xFFFFFFFF. */
    setup_card(0xC821);
    g_cfg[0x44 / 4] = 0x3;
    put_sys_cfg1(0xFFFFFFFFu);
    assert(hal_wifi_probe(&p) == 0);
    assert(p.found && p.pm_state == 3 && p.mapped && !p.regs_ok && p.cut == 0);

    /* 6. Нет PM capability. */
    setup_card(0xC821);
    g_cfg[0x04 / 4] = 0x0002u;                    /* Status без бита списка capability */
    put_sys_cfg1(0x00001000u);
    assert(hal_wifi_probe(&p) == 0);
    assert(p.pm_state == -1 && p.regs_ok);

    /* 7. Зацикленный список capability не должен вешать проверку. */
    setup_card(0xC821);
    g_cfg[0x40 / 4] = (0x40u << 8) | 0x09;        /* не PM, указывает сам на себя */
    put_sys_cfg1(0x00001000u);
    assert(hal_wifi_probe(&p) == 0);
    assert(p.pm_state == -1);

    /* 8. BAR2 — порты ввода-вывода: не отображаем. */
    setup_card(0xC821);
    g_cfg[0x18 / 4] = 0x0000E001u;
    assert(hal_wifi_probe(&p) == 0);
    assert(p.found && !p.bar_is_mem && !p.mapped && !p.regs_ok);

    /* 9. BAR2 не назначен (0). */
    setup_card(0xC821);
    g_cfg[0x18 / 4] = 0x4;
    g_cfg[0x1C / 4] = 0;
    assert(hal_wifi_probe(&p) == 0);
    assert(p.bar_is_mem && p.bar2 == 0 && !p.mapped);

    /* 10. Отображение BAR не удалось. */
    setup_card(0xC821);
    g_cfg[0x18 / 4] = 0x5A000004u;                /* другой адрес — кэш отображения не сработает */
    g_cfg[0x1C / 4] = 0;
    g_map_fail = 1;
    assert(hal_wifi_probe(&p) == 0);
    assert(p.found && !p.mapped && !p.regs_ok);

    /* 11. NULL. */
    assert(hal_wifi_probe(NULL) == -1);

    /* ================= Инициализация PHY/RF (rtw8821c_phy_set_param) ================= */
    hal_wifi_start_status_t st;
    static uint8_t efuse[512];
    const unsigned nvec = sizeof phy_vectors / sizeof phy_vectors[0];

    /* 12. Загрузчик таблиц сверяется с НЕЗАВИСИМО вычисленными эталонами: число записей,
     *     число событий (записи + паузы) и хэш всей последовательности по порядку. */
    setup_card(0xC821);
    put_sys_cfg1(3u << 12);
    assert(hal_wifi_probe(&p) == 0 && p.mapped);
    for (unsigned i = 0; i < nvec; i++) {
        g_log_n = 0;
        uint32_t n = rtw8821ce_test_load_tables(phy_vectors[i].cut, phy_vectors[i].pkg,
                                                phy_vectors[i].rfe_full);
        assert(g_log_n <= LOG_MAX);
        assert(n == phy_vectors[i].cfg_count);
        assert(g_log_n == phy_vectors[i].events);
        assert(log_hash() == phy_vectors[i].hash);
    }

    /* 12b. Коды пауз и запись RF: ветки, которых нет в текущих таблицах, но которые
     *      обязаны работать как в rtw88 (rtw_phy_cfg_bb / rtw_phy_cfg_rf). */
    static const struct { uint32_t code, us; } bb_delays[] = {
        { 0xFE, 50000 }, { 0xFD, 5000 }, { 0xFC, 1000 }, { 0xFB, 50 }, { 0xFA, 5 }, { 0xF9, 1 } };
    for (unsigned i = 0; i < sizeof bb_delays / sizeof bb_delays[0]; i++) {
        g_log_n = 0;
        rtw8821ce_test_cfg_bb(bb_delays[i].code, 0x12345678u);
        assert(g_log_n == 1 && g_log[0].w == 0 && g_log[0].v == bb_delays[i].us);
    }
    g_log_n = 0; rtw8821ce_test_cfg_bb(0x800, 0x12345678u);
    assert(g_log_n == 1 && g_log[0].w == 32 && g_log[0].a == 0x800 && g_log[0].v == 0x12345678u);
    g_log_n = 0; rtw8821ce_test_cfg_rf(0xFFE, 0);
    assert(g_log_n == 1 && g_log[0].w == 0 && g_log[0].v == 50000);
    g_log_n = 0; rtw8821ce_test_cfg_rf(0xFE, 0);
    assert(g_log_n == 1 && g_log[0].w == 0 && g_log[0].v == 100);
    g_log_n = 0; rtw8821ce_test_cfg_rf(0x18, 0x00010D24u);          /* адрес << 20 | данные */
    assert(g_log_n == 3 && g_log[0].w == 32 && g_log[0].a == 0xC90 && g_log[0].v == 0x01810D24u);
    assert(g_log[1].w == 0 && g_log[1].v == 13 && g_log[2].w == 0 && g_log[2].v == 1);
    g_log_n = 0; rtw8821ce_test_cfg_rf(0x1F8, 0xFFFFFFFFu);        /* адрес 8 бит, данные 20 бит, итог 28 бит */
    assert(g_log[0].v == 0x0F8FFFFFu);

    /* 13. Вся инициализация: cut D, корпус 1, RFE 4 (байт 0x24), кварц 42. */
    memset(efuse, 0xFF, sizeof efuse);
    efuse[0xCA] = 0x24;
    efuse[0xB9] = 42;
    setup_card(0xC821);
    put_sys_cfg1((3u << 12) | (9u << 16));            /* cut D, vendor 9, MP, 1T1R */
    assert(hal_wifi_probe(&p) == 0 && p.mapped && p.cut == 3);
    memset(&st, 0, sizeof st);
    g_log_n = 0;
    assert(rtw8821ce_test_phy_set_param(efuse, 1, &st) == 0);
    assert(g_log_n <= LOG_MAX);
    assert(st.phy_cut == 3 && st.phy_pkg == 1 && st.phy_rfe_full == 0x24 && st.phy_crystal_cap == 42);
    for (unsigned i = 0; i < nvec; i++)
        if (phy_vectors[i].cut == 3 && phy_vectors[i].pkg == 1 && phy_vectors[i].rfe_full == 0x24)
            assert(st.phy_cfg_count == phy_vectors[i].cfg_count);
    assert(st.phy_cfg_count > 2000);
    /* Домены BB/RF включены именно теми значениями, что в rtw88. */
    assert(g_regs[0x1F] == 0x07 && g_regs[0xEF] == 0x07);
    assert((g_regs[0x02] & 0x43) == 0x43);             /* PCIEA | BB_GLB_RST | BB_RSTB */
    /* Подстройка кварца: поля 6 бит в двух регистрах. */
    uint32_t v32;
    memcpy(&v32, g_regs + 0x24, 4);  assert(((v32 & 0x7E000000u) >> 25) == 42u);
    memcpy(&v32, g_regs + 0x28, 4);  assert(((v32 & 0x7Eu) >> 1) == 42u);
    memcpy(&v32, g_regs + 0xA2C, 4); assert((v32 & ((1u << 18) | (1u << 22))) == 0);
    memcpy(&v32, g_regs + 0x808, 4); assert((v32 & ((1u << 28) | (1u << 29))) == ((1u << 28) | (1u << 29)));
    /* RFE_CTRL8 для RFE-байта 0x24 (не 4 и не 0x28..0x2F) — 0x10000077. */
    memcpy(&v32, g_regs + 0xCB4, 4); assert(v32 == 0x10000077u);
    /* Beamforming по умолчанию (rtw_bf_phy_init + 0x1C94). */
    memcpy(&v32, g_regs + 0x14C0, 4); assert(v32 == 0x0001A000u);
    assert(g_regs[0x167C] == 0x70 && g_regs[0x45F] == 0x10);
    memcpy(&v32, g_regs + 0x1C94, 4); assert(v32 == 0xAFFFAFFFu);
    memcpy(&v32, g_regs + 0x6DC, 4);  assert(((v32 >> 24) & 0x3Fu) == 4u);
    /* Параметры канала запомнены для выбора канала. */
    memcpy(&v32, g_regs + 0xA24, 4);  assert(rtw8821ce_test_ch_param(0) == v32);
    memcpy(&v32, g_regs + 0xA28, 4);  assert(rtw8821ce_test_ch_param(1) == v32);
    memcpy(&v32, g_regs + 0xAAC, 4);  assert(rtw8821ce_test_ch_param(2) == v32);

    /* 14. RFE-байт 4 без бита корпуса: RFE_CTRL8 = 0x20000077; кварц 0xFF -> 0. */
    efuse[0xCA] = 0x04;
    efuse[0xB9] = 0xFF;
    setup_card(0xC821);
    put_sys_cfg1((3u << 12) | (9u << 16));
    assert(hal_wifi_probe(&p) == 0 && p.mapped);
    memset(&st, 0, sizeof st);
    assert(rtw8821ce_test_phy_set_param(efuse, 1, &st) == 0);
    assert(st.phy_pkg == 0 && st.phy_crystal_cap == 0);
    memcpy(&v32, g_regs + 0xCB4, 4); assert(v32 == 0x20000077u);
    memcpy(&v32, g_regs + 0x24, 4);  assert((v32 & 0x7E000000u) == 0);
    memcpy(&v32, g_regs + 0x28, 4);  assert((v32 & 0x7Eu) == 0);

    /* 15. Все отказы происходят ДО первой записи в радио. */
    memset(efuse, 0xFF, sizeof efuse);
    efuse[0xCA] = 0x24;
    setup_card(0xC821);
    put_sys_cfg1((3u << 12) | (9u << 16));
    assert(hal_wifi_probe(&p) == 0 && p.mapped);

    memset(&st, 0, sizeof st); g_log_n = 0;                    /* eFuse не разобрана */
    assert(rtw8821ce_test_phy_set_param(efuse, 0, &st) == HAL_WIFI_PHY_E_NOEFUSE);
    assert(g_log_n == 0);

    uint8_t blank[512]; memset(blank, 0xFF, sizeof blank);     /* «пустая» eFuse: RFE 0xFF */
    memset(&st, 0, sizeof st); g_log_n = 0;
    assert(rtw8821ce_test_phy_set_param(blank, 1, &st) == HAL_WIFI_PHY_E_RFE);
    assert(g_log_n == 0 && st.phy_rfe_full == 0xFF);

    static const uint8_t bad_rfe[] = { 0x01, 0x03, 0x05, 0x07, 0x08, 0x1E };
    for (unsigned i = 0; i < sizeof bad_rfe; i++) {            /* неподдерживаемые RFE */
        efuse[0xCA] = bad_rfe[i];
        memset(&st, 0, sizeof st); g_log_n = 0;
        assert(rtw8821ce_test_phy_set_param(efuse, 1, &st) == HAL_WIFI_PHY_E_RFE);
        assert(g_log_n == 0 && st.phy_cfg_count == 0);
    }
    efuse[0xCA] = 0x24;

    put_sys_cfg1((3u << 12) | (1u << 27));                     /* 2T2R: таблицы только для 1 пути */
    memset(&st, 0, sizeof st); g_log_n = 0;
    assert(rtw8821ce_test_phy_set_param(efuse, 1, &st) == HAL_WIFI_PHY_E_RFTYPE);
    assert(g_log_n == 0);

    put_sys_cfg1(0xFFFFFFFFu);                                 /* чип не отвечает */
    memset(&st, 0, sizeof st); g_log_n = 0;
    assert(rtw8821ce_test_phy_set_param(efuse, 1, &st) == HAL_WIFI_PHY_E_NORESP);
    assert(g_log_n == 0);

    /* BB молчит после включения: только 4 записи SYS_FUNC_EN, RF_CTRL и WLRF1+3 и
     * две паузы по 10 мкс — таблицы не грузятся. */
    put_sys_cfg1((3u << 12) | (9u << 16));
    memset(g_regs + 0x808, 0xFF, 4);
    memset(&st, 0, sizeof st); g_log_n = 0;
    assert(rtw8821ce_test_phy_set_param(efuse, 1, &st) == HAL_WIFI_PHY_E_NORESP);
    assert(g_log_n == 8 && st.phy_cfg_count == 0);
    assert(g_log[4].w == 8 && g_log[4].a == 0x1F && g_log[4].v == 0x07);
    assert(g_log[5].w == 0 && g_log[5].v == 10 && g_log[7].w == 0 && g_log[7].v == 10);

    /* ================= Загрузка прошивки (стадия 4) на имитации оборудования ================= */
    hal_wifi_fw_info_t fwi;
    assert(hal_wifi_firmware_info(&fwi) == 0);
    const uint32_t tot[3] = { fwi.dmem_size + 8u, fwi.imem_size + 8u, fwi.emem_size + 8u };
    const uint32_t dst[3] = { fwi.dmem_addr, fwi.imem_addr, fwi.emem_addr };
    uint8_t d_sec, d_step; int8_t d_sub; uint32_t d_off;
    uint16_t mc;

    #define FW_MOCK_RESET(bcn, sts, boot) do { \
        setup_card(0xC821); put_sys_cfg1((3u << 12) | (9u << 16)); \
        assert(hal_wifi_probe(&p) == 0 && p.mapped); \
        memset(&mk, 0, sizeof mk); \
        mk.active = 1; mk.bcn_valid = (bcn); mk.sts_always = (sts); mk.fw_boot = (boot); mk.sec = -1; \
        for (int q = 0; q < 3; q++) mk.total[q] = tot[q]; \
        g_log_n = 0; \
    } while (0)

    /* 16. Нормальная загрузка. Бит ошибки суммы единица на всех промежуточных кусках —
     *     драйвер обязан проверять его только в конце секции (прежний код падал на первом). */
    FW_MOCK_RESET(1, 0, 1);
    assert(rtw8821ce_test_firmware_download() == 0);
    for (int q = 0; q < 3; q++) assert(mk.chunks[q] == chunks_of(tot[q]));
    assert(mk.cont_bad == 0);
    unsigned k = 0;
    for (int q = 0; q < 3; q++)
        for (uint32_t i = 0; i < chunks_of(tot[q]); i++, k++) {
            assert(mk.sa[k] == 0x18780030u);                    /* TX FIFO + 48 байт дескриптора */
            assert(mk.da[k] == dst[q] + i * 4096u);
        }
    assert(k == mk.n_sa && k == mk.n_da);
    memcpy(&mc, g_regs + 0x80, 2);
    assert((mc & 0x78u) == 0x78u);                              /* IMEM/DMEM: DW_OK и CHKSUM_OK */
    assert((mc & 0x4000u) && !(mc & 0x0001u));                  /* FW_DW_RDY есть, MCUFWDL_EN снят */
    /* Сброс платформы WLAN идёт через REG_CPU_DMEM_CON+2 = 0x1082 (в патче был адрес 0x010A). */
    assert((g_regs[0x1082] & 0x01u) == 0x01u && g_regs[0x010A] == 0);

    /* 17. Контрольная сумма секции не сошлась: DW_OK выставлен, CHKSUM_OK снят, диагностика
     *     указывает шаг «сумма секции». */
    FW_MOCK_RESET(1, 1, 1);
    assert(rtw8821ce_test_firmware_download() == -2);
    rtw8821ce_test_fw_diag(&d_sec, &d_step, &d_sub, &d_off);
    assert(d_sec == 0 && d_step == 3 && d_sub == -3 && d_off == tot[0]);
    memcpy(&mc, g_regs + 0x80, 2);
    assert((mc & (1u << 5)) && !(mc & (1u << 6)));
    assert(!(mc & 0x0001u));

    /* 18. Страница прошивки не стала «валидной» (BCN_VALID не пришёл): отказ до первого DDMA. */
    FW_MOCK_RESET(0, 0, 1);
    assert(rtw8821ce_test_firmware_download() == -2);
    rtw8821ce_test_fw_diag(&d_sec, &d_step, &d_sub, &d_off);
    assert(d_sec == 0 && d_step == 1 && d_sub == -3 && d_off == 0);
    assert(mk.chunks[0] == 0 && mk.n_da == 0);

    /* 19. Прошивка загружена, но не стартовала (нет FW_INIT_RDY). */
    FW_MOCK_RESET(1, 0, 0);
    assert(rtw8821ce_test_firmware_download() == -4);
    rtw8821ce_test_fw_diag(&d_sec, &d_step, &d_sub, &d_off);
    assert(d_step == 5 && d_sub == -4);
    memcpy(&mc, g_regs + 0x80, 2);
    assert((mc & 0x78u) == 0x78u && (mc & 0x4000u));            /* сама загрузка прошла */
    mk.active = 0;

    /* ================= Включение питания (стадия 2): сверка с таблицами rtw88 ================= */
    const unsigned npw = sizeof pwr_on_writes / sizeof pwr_on_writes[0];
    assert(npw == 16);
    /* Правила имитации в тесте рассчитаны ровно на эти два опроса из таблицы rtw88. */
    assert(pwr_on_polls[0].off == 0x0006 && pwr_on_polls[0].mask == 0x02 && pwr_on_polls[0].val == 0x02);
    assert(pwr_on_polls[1].off == 0x0005 && pwr_on_polls[1].mask == 0x01 && pwr_on_polls[1].val == 0x00);

    #define PW_RESET() do { \
        setup_card(0xC821); put_sys_cfg1((3u << 12) | (9u << 16)); \
        assert(hal_wifi_probe(&p) == 0 && p.mapped); \
        memset(&ch, 0, sizeof ch); ch.pw_active = 1; mk.active = 0; g_log_n = 0; \
    } while (0)
    #define PW_PREFIX(n) do { for (unsigned i_ = 0; i_ < (n); i_++) \
        assert(g_log[i_].w == 8 && g_log[i_].a == pwr_on_writes[i_].off && g_log[i_].v == pwr_on_writes[i_].val); \
    } while (0)

    /* 20. Нормальное включение: те же 16 записей в том же порядке, что в таблицах rtw88. */
    PW_RESET();
    assert(rtw8821ce_test_card_power_on() == 0);
    assert(g_log_n == npw);
    PW_PREFIX(npw);

    /* 21. Питание не стало готовым (0x0006 бит 1): отказ -1 на первом опросе, дальше не идём. */
    PW_RESET(); ch.pw_no_ready = 1;
    assert(rtw8821ce_test_card_power_on() == -1);
    assert(g_log_n == pwr_on_polls[0].after_writes);
    PW_PREFIX(g_log_n);

    /* 22. Бит включения MAC (0x0005 бит 0) не сбросился: отказ -2 на втором опросе. */
    PW_RESET(); ch.pw_stuck_on = 1;
    assert(rtw8821ce_test_card_power_on() == -2);
    assert(g_log_n == pwr_on_polls[1].after_writes);
    PW_PREFIX(g_log_n);

    /* 23. Окно регистров «умерло» к концу последовательности: -3. */
    PW_RESET(); ch.pw_dead_at_end = 1;
    assert(rtw8821ce_test_card_power_on() == -3);
    assert(g_log_n == npw);
    memset(&ch, 0, sizeof ch);

    /* ================= Разбор логической eFuse (как rtw_dump_logical_efuse_map) ================= */
    /* Кодировщик заголовков написан в тесте заново по описанию формата в rtw88 efuse.c;
     * ожидаемая логическая карта строится вместе с физической, независимо от декодера. */
    static uint8_t ph[512], ex[512], lg[512];
    unsigned ep;
    #define EF_RESET() do { memset(ph, 0xFF, sizeof ph); memset(ex, 0xFF, sizeof ex); ep = 0; } while (0)
    #define EF_PUT(blk, en, ...) do { \
        const uint8_t dd_[] = { __VA_ARGS__ }; efuse_put(ph, &ep, ex, (blk), (en), dd_); } while (0)

    /* 24. Пустая eFuse: логическая карта вся 0xFF. */
    EF_RESET();
    assert(rtw8821ce_test_decode_efuse(ph, lg) == 0);
    assert(memcmp(lg, ex, 512) == 0);

    /* 25. Заголовки по 1 и по 2 байта, частичные слова, перезапись, самый старший блок. */
    EF_RESET();
    EF_PUT(0, 0x0, 1, 2, 3, 4, 5, 6, 7, 8);                  /* 1 байт: все 4 слова */
    EF_PUT(3, 0xA, 0x11, 0x12, 0x33, 0x34);                  /* слова 0 и 2 (en = 1010) */
    EF_PUT(15, 0x7, 0xF0, 0xF1);                             /* 1 байт, блок 15: слово 3 */
    EF_PUT(26, 0x8, 0x00, 0xE0, 0x4C, 0x12, 0x34, 0x56);     /* 2 байта: блок 26, где MAC (0xD0) */
    EF_PUT(63, 0xE, 0xAA, 0xBB);                             /* последний блок логической карты */
    EF_PUT(0, 0xE, 0x99, 0x98);                              /* перезапись слова 0 блока 0 */
    assert(rtw8821ce_test_decode_efuse(ph, lg) == 0);
    assert(memcmp(lg, ex, 512) == 0);
    assert(lg[0] == 0x99 && lg[1] == 0x98 && lg[2] == 3);    /* перезапись не задела соседей */
    assert(lg[0xD0] == 0x00 && lg[0xD1] == 0xE0 && lg[0xD5] == 0x56 && lg[0xD6] == 0xFF);
    assert(lg[504] == 0xAA && lg[505] == 0xBB);

    /* 26. Заголовок из 2 байт со вторым байтом 0xFF — конец таблицы; то, что после, не читается. */
    EF_RESET();
    EF_PUT(1, 0xE, 0x21, 0x22);
    ph[ep++] = 0x8F; ph[ep++] = 0xFF;                        /* (hdr1 & 0x1F) == 0x0F и hdr2 == 0xFF */
    { unsigned q = ep; uint8_t ghost[2] = { 0x55, 0x66 }; efuse_put(ph, &q, ex /*не учитывается*/, 2, 0xE, ghost); }
    memset(ex + 16, 0xFF, 2);                                /* «призрачная» запись не должна попасть в карту */
    assert(rtw8821ce_test_decode_efuse(ph, lg) == 0);
    assert(memcmp(lg, ex, 512) == 0 && lg[16] == 0xFF);

    /* 27. Блок 64 не помещается в 512 байт логической карты: ошибка, как в rtw88. */
    EF_RESET();
    EF_PUT(5, 0xE, 0x01, 0x02);
    { uint8_t d8[8] = { 1, 2, 3, 4, 5, 6, 7, 8 }; unsigned q = ep; uint8_t sink[512]; memset(sink, 0xFF, sizeof sink);
      efuse_put(ph, &q, sink, 64, 0x0, d8); }
    assert(rtw8821ce_test_decode_efuse(ph, lg) == -1);

    /* 28. Граница физической области: данные доходят до индекса 416 (первый байт защищённой
     *     области читать можно, как в rtw88), но не дальше. */
    EF_RESET();
    memset(ph, 0x1F, 408);                                   /* 408 «пустых» заголовков (en = 0xF): ничего не пишут */
    ep = 408;
    { uint8_t d8[8] = { 1, 2, 3, 4, 5, 6, 7, 8 };
      ph[ep++] = 0x10;                                       /* блок 1, все слова: данные 409..416 */
      memcpy(ph + ep, d8, 8); }
    memcpy(ex + 8, (uint8_t[]){ 1, 2, 3, 4, 5, 6, 7, 8 }, 8);
    assert(rtw8821ce_test_decode_efuse(ph, lg) == 0);
    assert(memcmp(lg, ex, 512) == 0);
    /* То же, но заголовок на 4 байта правее: данные уже не помещаются. */
    EF_RESET();
    memset(ph, 0x1F, 412);
    ph[412] = 0x10;                                          /* данные 413..420: слово 2 уже за границей */
    memset(ph + 413, 0x5A, 8);
    assert(rtw8821ce_test_decode_efuse(ph, lg) == -1);

    /* 29. Защищённый хвост (последние 96 байт) не разбирается, даже если там «валидный» заголовок. */
    EF_RESET();
    memset(ph, 0x1F, 416);                                   /* заголовки без слов до самой границы */
    ph[416] = 0xF7;                                          /* блок 15, слово 3 (en = 0111) */
    ph[417] = 0xDE; ph[418] = 0xAD;
    assert(rtw8821ce_test_decode_efuse(ph, lg) == 0);
    assert(memcmp(lg, ex, 512) == 0 && lg[0x7E] == 0xFF && lg[0x7F] == 0xFF);

    /* ================= Инициализация MAC (rtw_mac_init) ================= */
    /* Эталон — отдельная модель rtw_mac_init(), которую считает tools/gen_rtw8821c_hw_vectors.py
     * по исходным заголовкам rtw88: каждая запись (ширина, смещение, значение) по порядку. */
    const unsigned nmac = sizeof mac_init_writes / sizeof mac_init_writes[0];
    assert(nmac > 50);
    #define MAC_RESET() do { \
        setup_card(0xC821); put_sys_cfg1((3u << 12) | (9u << 16)); \
        assert(hal_wifi_probe(&p) == 0 && p.mapped); \
        memset(&ch, 0, sizeof ch); ch.mac_active = 1; mk.active = 0; g_log_n = 0; \
    } while (0)
    #define MAC_PREFIX_OK(n) do { \
        assert(g_log_n == (n)); \
        for (unsigned q_ = 0; q_ < (n); q_++) \
            assert(g_log[q_].w == mac_init_writes[q_].w && g_log[q_].a == mac_init_writes[q_].a && \
                   g_log[q_].v == mac_init_writes[q_].v); \
    } while (0)

    /* После префикса допустимы только паузы опроса по времени (событие нулевой ширины). */
    #define MAC_PREFIX_THEN_ONLY_DELAYS(n) do { \
        assert(g_log_n >= (n)); \
        for (unsigned q_ = 0; q_ < (n); q_++) \
            assert(g_log[q_].w == mac_init_writes[q_].w && g_log[q_].a == mac_init_writes[q_].a && \
                   g_log[q_].v == mac_init_writes[q_].v); \
        for (unsigned q_ = (n); q_ < g_log_n && q_ < LOG_MAX; q_++) \
            assert(g_log[q_].w == 0 && g_log[q_].v == 50);       /* журнал хранит первые LOG_MAX событий */ \
    } while (0)

    /* 62. Нормальная инициализация: все записи, их порядок и значения совпадают с эталоном. */
    MAC_RESET();
    assert(rtw8821ce_test_mac_init() == 0);
    MAC_PREFIX_OK(nmac);
    { uint16_t b, pq, h2, drv;
      rtw8821ce_test_fifo(&b, &pq, &h2, &drv);
      assert(b == V_MAC_RSVD_BOUNDARY && pq == V_MAC_PUBQ_PAGES && h2 == V_MAC_H2CQ_PAGE && drv == b); }
    { uint16_t v16; uint32_t v32;
      memcpy(&v16, g_regs + V_REG_CR, 2);           assert(v16 == V_MAC_CR_FINAL);      /* TX/RX DMA включены */
      memcpy(&v16, g_regs + V_REG_TXDMA_PQ_MAP, 2); assert(v16 == V_MAC_PQMAP_FINAL);   /* отображение очередей */
      memcpy(&v32, g_regs + V_REG_RCR, 4);          assert(v32 == V_MAC_RCR_FINAL); }   /* фильтр приёма + PHY status */

    /* 63. AUTO_LLT не завершился: отказ -2 сразу после запуска таблицы страниц, дальше записей нет. */
    MAC_RESET(); ch.llt_stuck = 1;
    assert(rtw8821ce_test_mac_init() == -2);
    MAC_PREFIX_THEN_ONLY_DELAYS(V_MAC_EV_AFTER_LLT);
    assert(g_log_n > V_MAC_EV_AFTER_LLT);                      /* опрос действительно ждал */

    /* 64. Очередь H2C не пуста: отказ -3 после настройки H2C, протокол/EDCA/WMAC не настраиваются. */
    MAC_RESET(); ch.h2c_busy = 1;
    assert(rtw8821ce_test_mac_init() == -3);
    MAC_PREFIX_OK(V_MAC_EV_AFTER_H2C);
    memset(&ch, 0, sizeof ch);

    /* ================= Приём кадров из кольца RX ================= */
    /* Дескрипторы кодируются здесь по позициям полей, взятым заново из rx.h и rtw8821c.h
     * (tools/gen_rtw8821c_hw_vectors.py), и «подкладываются» в буферы приёма как это делает карта. */
    struct rxd {
        uint32_t pkt_len, crc, icv, drv_info_units, enc, shift, physt, swdec, c2h, rate, macid, ppdu, tsf;
    };
    #define PUTF(w, lo, hi, val) do { \
        uint32_t m_ = ((hi) == 31 ? 0xFFFFFFFFu : ((1u << ((hi) + 1)) - 1u)) & ~((1u << (lo)) - 1u); \
        (w) = ((w) & ~m_) | (((uint32_t)(val) << (lo)) & m_); } while (0)
    #define PUT_LE32(buf, off, v) do { uint32_t v_ = (v); \
        (buf)[(off)] = (uint8_t)v_; (buf)[(off) + 1] = (uint8_t)(v_ >> 8); \
        (buf)[(off) + 2] = (uint8_t)(v_ >> 16); (buf)[(off) + 3] = (uint8_t)(v_ >> 24); } while (0)

    /* Заполняет буфер idx как «карта»: дескриптор, PHY-статус (32 байта) и тело кадра. */
    #define RX_BUILD(idx, d, phy32, body, bodylen) do { \
        uint8_t *b_ = rtw8821ce_test_rx_buffer(idx); \
        memset(b_, 0xEE, 200); \
        uint32_t w_[6] = { 0, 0, 0, 0, 0, 0 }; \
        PUTF(w_[0], V_RXD_W0_PKT_LEN_LO, V_RXD_W0_PKT_LEN_HI, (d).pkt_len); \
        PUTF(w_[0], V_RXD_W0_CRC32_LO, V_RXD_W0_CRC32_HI, (d).crc); \
        PUTF(w_[0], V_RXD_W0_ICV_ERR_LO, V_RXD_W0_ICV_ERR_HI, (d).icv); \
        PUTF(w_[0], V_RXD_W0_DRV_INFO_SIZE_LO, V_RXD_W0_DRV_INFO_SIZE_HI, (d).drv_info_units); \
        PUTF(w_[0], V_RXD_W0_ENC_TYPE_LO, V_RXD_W0_ENC_TYPE_HI, (d).enc); \
        PUTF(w_[0], V_RXD_W0_SHIFT_LO, V_RXD_W0_SHIFT_HI, (d).shift); \
        PUTF(w_[0], V_RXD_W0_PHYST_LO, V_RXD_W0_PHYST_HI, (d).physt); \
        PUTF(w_[0], V_RXD_W0_SWDEC_LO, V_RXD_W0_SWDEC_HI, (d).swdec); \
        PUTF(w_[1], V_RXD_W1_MACID_LO, V_RXD_W1_MACID_HI, (d).macid); \
        PUTF(w_[2], V_RXD_W2_C2H_LO, V_RXD_W2_C2H_HI, (d).c2h); \
        PUTF(w_[2], V_RXD_W2_PPDU_CNT_LO, V_RXD_W2_PPDU_CNT_HI, (d).ppdu); \
        PUTF(w_[3], V_RXD_W3_RX_RATE_LO, V_RXD_W3_RX_RATE_HI, (d).rate); \
        w_[5] = (d).tsf; \
        for (unsigned i_ = 0; i_ < 6; i_++) PUT_LE32(b_, 4 * i_, w_[i_]); \
        rx_copy(b_ + V_RX_PKT_DESC_SZ + (d).shift, (phy32), 32); \
        rx_copy(b_ + V_RX_PKT_DESC_SZ + (d).drv_info_units * 8 + (d).shift, (body), (bodylen)); \
    } while (0)

    /* Слово PHY-статуса: поле из позиций rtw88. */
    #define PHYW(ps, w, lo, hi, val) do { uint32_t t_ = (uint32_t)(ps)[4*(w)] | ((uint32_t)(ps)[4*(w)+1] << 8) | \
        ((uint32_t)(ps)[4*(w)+2] << 16) | ((uint32_t)(ps)[4*(w)+3] << 24); PUTF(t_, lo, hi, val); PUT_LE32(ps, 4*(w), t_); } while (0)

    /* Захват того, что получил обработчик (указатель действителен только внутри вызова). */
    static struct { unsigned n; hal_wifi_rx_frame_t f[8]; uint8_t head[8][16]; const uint8_t *ptr[8]; } cap;
    void rx_cap(const hal_wifi_rx_frame_t *f, void *c) {
        (void)c;
        if (cap.n < 8) {
            cap.f[cap.n] = *f; cap.ptr[cap.n] = f->data;
            for (unsigned i = 0; i < 16 && i < f->len; i++) cap.head[cap.n][i] = f->data[i];
            cap.n++;
        }
    }
    #define RX_ENV() do { \
        setup_card(0xC821); put_sys_cfg1((3u << 12) | (9u << 16)); \
        assert(hal_wifi_probe(&p) == 0 && p.mapped); \
        memset(&ch, 0, sizeof ch); mk.active = 0; memset(&vp, 0, sizeof vp); \
        assert(rtw8821ce_test_init_rings(1) == 0); \
        rtw8821ce_test_rx_reset(); memset(&cap, 0, sizeof cap); \
        rtw8821ce_test_set_efuse_byte(0xCA, 0x00); g_log_n = 0; \
    } while (0)
    #define RX_HW(idx) do { uint32_t v_ = ((uint32_t)(idx) << V_RX_HW_IDX_LO); memcpy(g_regs + V_RTK_PCI_RXBD_IDX_MPDUQ, &v_, 4); } while (0)

    static const uint8_t beacon_hdr[16] = { 0x80, 0x00, 0x00, 0x00, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 1, 2, 3, 4, 5, 6 };
    struct rxd D;

    /* 65. Кольцо пусто: ничего не обрабатывается, индекс чтения всё равно записывается, как в rtw88. */
    RX_ENV(); RX_HW(0);
    assert(hal_wifi_rx_poll(rx_cap, NULL, 16) == 0 && cap.n == 0);
    assert(g_log_n == 1 && g_log[0].w == 16 && g_log[0].a == V_RTK_PCI_RXBD_IDX_MPDUQ && g_log[0].v == 0);

    /* 66. Кадр OFDM/HT с PHY-статусом (страница 1): уровень, полоса, смещение данных, возврат буфера. */
    RX_ENV();
    memset(&D, 0, sizeof D); D.pkt_len = 100; D.drv_info_units = V_PHY_STATUS_SIZE; D.physt = 1;
    D.rate = V_DESC_RATEMCS0; D.macid = 5; D.ppdu = 2; D.tsf = 0xA1B2C3D4u; D.enc = 0; D.swdec = 0;
    { uint8_t ps[32] = { 0 };
      ps[0] = 1;                                                         /* страница 1 */
      PHYW(ps, V_PHY_P1_PWDB_A_W, V_PHY_P1_PWDB_A_LO, V_PHY_P1_PWDB_A_HI, 50);
      PHYW(ps, V_PHY_P1_HT_RXSC_W, V_PHY_P1_HT_RXSC_LO, V_PHY_P1_HT_RXSC_HI, 9);
      RX_BUILD(0, D, ps, beacon_hdr, 16); }
    rtw8821ce_test_rx_set_tag_field(0, 0); RX_HW(1);
    assert(hal_wifi_rx_poll(rx_cap, NULL, 16) == 1 && cap.n == 1);
    assert(cap.f[0].len == 100 && cap.f[0].rate == V_DESC_RATEMCS0 && !cap.f[0].is_c2h && !cap.f[0].crc_err);
    assert(cap.f[0].has_signal && cap.f[0].signal_dbm == -60);            /* 50 - 110 */
    assert(cap.f[0].bw == 1);                                             /* rxsc 9..12 -> 40 МГц */
    assert(cap.f[0].cam_id == 5 && cap.f[0].ppdu_cnt == 2 && cap.f[0].tsf_low == 0xA1B2C3D4u);
    assert(cap.ptr[0] == rtw8821ce_test_rx_buffer(0) + V_RX_PKT_DESC_SZ + V_PHY_STATUS_SIZE * 8);
    assert(memcmp(cap.head[0], beacon_hdr, 16) == 0);
    { uint16_t bs, tg; uint32_t dm;                                       /* буфер возвращён карте */
      rtw8821ce_test_rx_bd(0, &bs, &tg, &dm);
      assert(bs == V_RX_BUF_SIZE && tg == 0 && dm == rtw8821ce_test_rx_dma(0)); }
    assert(g_log_n == 1 && g_log[0].w == 16 && g_log[0].a == V_RTK_PCI_RXBD_IDX_MPDUQ && g_log[0].v == 1);
    { hal_wifi_rx_stats_t st; hal_wifi_rx_stats(&st);
      assert(st.elements == 1 && st.frames == 1 && st.rp == 1 && st.tag == 1 && st.hw_idx == 1 && st.ready); }

    /* 67. Скорости: для (11M, MCS0) полоса берётся из L_RXSC, иначе из HT_RXSC; rxsc 0 — из RF_MODE. */
    static const struct { unsigned rate, field_legacy, rxsc, rf_mode; uint8_t bw; } bwc[] = {
        { V_DESC_RATE6M, 1, 3, 0, 0 },  { V_DESC_RATE6M, 1, 10, 0, 1 }, { V_DESC_RATE6M, 1, 13, 0, 2 },
        { V_DESC_RATE6M, 1, 0, 2, 2 },  { V_DESC_RATEMCS0, 0, 4, 0, 0 }, { V_DESC_RATEMCS0, 0, 12, 0, 1 },
        { V_DESC_RATEMCS0, 0, 15, 0, 2 }, { V_DESC_RATEMCS0, 0, 0, 1, 1 },
        { V_DESC_RATE11M + 1, 1, 9, 0, 1 },                              /* 6M: первая «OFDM» скорость после 11M */
    };
    for (unsigned i = 0; i < sizeof bwc / sizeof bwc[0]; i++) {
        RX_ENV();
        memset(&D, 0, sizeof D); D.pkt_len = 40; D.drv_info_units = 4; D.physt = 1; D.rate = bwc[i].rate;
        uint8_t ps[32] = { 0 }; ps[0] = 1;
        PHYW(ps, V_PHY_P1_PWDB_A_W, V_PHY_P1_PWDB_A_LO, V_PHY_P1_PWDB_A_HI, 70);
        if (bwc[i].field_legacy) PHYW(ps, V_PHY_P1_L_RXSC_W, V_PHY_P1_L_RXSC_LO, V_PHY_P1_L_RXSC_HI, bwc[i].rxsc);
        else                     PHYW(ps, V_PHY_P1_HT_RXSC_W, V_PHY_P1_HT_RXSC_LO, V_PHY_P1_HT_RXSC_HI, bwc[i].rxsc);
        PHYW(ps, V_PHY_P1_RF_MODE_W, V_PHY_P1_RF_MODE_LO, V_PHY_P1_RF_MODE_HI, bwc[i].rf_mode);
        RX_BUILD(0, D, ps, beacon_hdr, 16); RX_HW(1);
        assert(hal_wifi_rx_poll(rx_cap, NULL, 1) == 1 && cap.n == 1);
        assert(cap.f[0].bw == bwc[i].bw && cap.f[0].signal_dbm == -40);
    }
    /* Поле PWDB в «чужом» слове не мешает: другая скорость — другое поле RXSC (значение не берётся). */

    /* 68. CCK (страница 0): уровень = усиление LNA - 2 * VGA; таблица зависит от RFE; индекс LNA
     *     за пределами таблицы даёт -120. Индекс собирается как (LNA_H << 3) | LNA_L. */
    static const struct { unsigned rfe, lna_h, lna_l, vga; } cck[] = {
        { 0x00, 0, 2, 10 }, { 0x00, 0, 7, 0 }, { 0x00, 1, 0, 3 },      /* таблица 0 (8 значений): индекс 8 вне её */
        { 0x02, 0, 2, 10 }, { 0x04, 1, 7, 31 }, { 0x24, 1, 3, 0 },     /* таблица 1 (16 значений); 0x24 & 0x1F = 4 */
    };
    for (unsigned i = 0; i < sizeof cck / sizeof cck[0]; i++) {
        RX_ENV();
        rtw8821ce_test_set_efuse_byte(0xCA, (uint8_t)cck[i].rfe);
        memset(&D, 0, sizeof D); D.pkt_len = 40; D.drv_info_units = 4; D.physt = 1; D.rate = V_DESC_RATE1M;
        uint8_t ps[32] = { 0 }; ps[0] = 0;
        PHYW(ps, V_PHY_P0_VGA_W, V_PHY_P0_VGA_LO, V_PHY_P0_VGA_HI, cck[i].vga);
        PHYW(ps, V_PHY_P0_LNA_L_W, V_PHY_P0_LNA_L_LO, V_PHY_P0_LNA_L_HI, cck[i].lna_l);
        PHYW(ps, V_PHY_P0_LNA_H_W, V_PHY_P0_LNA_H_LO, V_PHY_P0_LNA_H_HI, cck[i].lna_h);
        RX_BUILD(0, D, ps, beacon_hdr, 16); RX_HW(1);
        assert(hal_wifi_rx_poll(rx_cap, NULL, 1) == 1 && cap.n == 1 && cap.f[0].has_signal && cap.f[0].bw == 0);
        const unsigned idx = (cck[i].lna_h << 3) | cck[i].lna_l;
        const int *tbl = (cck[i].rfe & 0x1F) == 0 ? V_lna_gain_0 : V_lna_gain_1;
        const unsigned n = (cck[i].rfe & 0x1F) == 0 ? 8 : 16;
        const int expect = idx >= n ? -120 : tbl[idx] - 2 * (int)cck[i].vga;
        assert(cap.f[0].signal_dbm == expect);
    }

    /* 69. Без PHY-статуса сигнала нет; страница 2 — «неизвестная», сигнала нет, кадр всё равно доставлен. */
    RX_ENV();
    memset(&D, 0, sizeof D); D.pkt_len = 30; D.rate = V_DESC_RATE6M;
    RX_BUILD(0, D, NULL, beacon_hdr, 16);
    { uint8_t ps[32] = { 0 }; ps[0] = 2; memset(&D, 0, sizeof D); D.pkt_len = 31; D.drv_info_units = 4; D.physt = 1; D.rate = V_DESC_RATE6M;
      RX_BUILD(1, D, ps, beacon_hdr, 16); }
    RX_HW(2);
    assert(hal_wifi_rx_poll(rx_cap, NULL, 16) == 2 && cap.n == 2 && !cap.f[0].has_signal && !cap.f[1].has_signal);
    { hal_wifi_rx_stats_t st; hal_wifi_rx_stats(&st); assert(st.phy_unknown_page == 1 && st.frames == 2); }

    /* 70. C2H (ответ прошивки): данные с pkt_offset, без PHY-разбора, считается отдельно. */
    RX_ENV();
    memset(&D, 0, sizeof D); D.pkt_len = 12; D.c2h = 1; D.rate = 0;
    { const uint8_t c2h[12] = { 0x0A, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11 }; RX_BUILD(0, D, NULL, c2h, 12); }
    RX_HW(1);
    assert(hal_wifi_rx_poll(rx_cap, NULL, 16) == 1 && cap.n == 1 && cap.f[0].is_c2h && !cap.f[0].has_signal);
    assert(cap.ptr[0] == rtw8821ce_test_rx_buffer(0) + V_RX_PKT_DESC_SZ && cap.head[0][0] == 0x0A);
    { hal_wifi_rx_stats_t st; hal_wifi_rx_stats(&st); assert(st.c2h == 1 && st.frames == 0); }

    /* 71. Сдвиг и drv_info входят в смещение: 24 + 32 + 2. */
    RX_ENV();
    memset(&D, 0, sizeof D); D.pkt_len = 20; D.drv_info_units = 4; D.shift = 2; D.physt = 1; D.rate = V_DESC_RATE6M;
    { uint8_t ps[32] = { 0 }; ps[0] = 1; PHYW(ps, V_PHY_P1_PWDB_A_W, V_PHY_P1_PWDB_A_LO, V_PHY_P1_PWDB_A_HI, 60);
      RX_BUILD(0, D, ps, beacon_hdr, 16); }
    RX_HW(1);
    assert(hal_wifi_rx_poll(rx_cap, NULL, 16) == 1 && cap.ptr[0] == rtw8821ce_test_rx_buffer(0) + 24 + 32 + 2);
    assert(cap.f[0].signal_dbm == -50 && memcmp(cap.head[0], beacon_hdr, 16) == 0);

    /* 72. Неверные дескрипторы пропускаются и возвращаются карте (invalid), доставки нет. */
    struct { struct rxd d; const char *why; } bad[] = {
        { { .pkt_len = 40, .rate = V_DESC_RATE_MAX }, "скорость вне диапазона" },
        { { .pkt_len = 40, .drv_info_units = 3, .rate = 4 }, "drv_info не равен размеру PHY-статуса" },
        { { .pkt_len = 11455, .rate = 4 }, "кадр длиннее 11454" },
        { { .pkt_len = 4, .rate = 4 }, "кадр не длиннее FCS" },
        { { .pkt_len = 0, .rate = 4 }, "пустой кадр" },
        { { .pkt_len = 40, .physt = 1, .rate = 4 }, "статус заявлен, места нет" },
    };
    for (unsigned i = 0; i < sizeof bad / sizeof bad[0]; i++) {
        RX_ENV();
        RX_BUILD(0, bad[i].d, NULL, beacon_hdr, 16); RX_HW(1);
        assert(hal_wifi_rx_poll(rx_cap, NULL, 16) == 1 && cap.n == 0);
        hal_wifi_rx_stats_t st; hal_wifi_rx_stats(&st);
        assert(st.invalid == 1 && st.frames == 0 && st.elements == 1 && st.rp == 1);
        uint16_t bs, tg; uint32_t dm; rtw8821ce_test_rx_bd(0, &bs, &tg, &dm);
        assert(bs == V_RX_BUF_SIZE && dm == rtw8821ce_test_rx_dma(0));
    }
    /* C2H проверяется до длины FCS: короткий C2H годен. */
    RX_ENV();
    memset(&D, 0, sizeof D); D.pkt_len = 2; D.c2h = 1;
    RX_BUILD(0, D, NULL, beacon_hdr, 2); RX_HW(1);
    assert(hal_wifi_rx_poll(rx_cap, NULL, 16) == 1 && cap.n == 1 && cap.f[0].is_c2h);

    /* 73. Кадр не помещается в буфер вместе со смещением — пропускается как oversized. */
    RX_ENV();
    memset(&D, 0, sizeof D); D.pkt_len = 11454; D.drv_info_units = 4; D.shift = 3; D.rate = V_DESC_RATE6M;
    RX_BUILD(0, D, NULL, beacon_hdr, 16); RX_HW(1);
    assert(hal_wifi_rx_poll(rx_cap, NULL, 16) == 1 && cap.n == 0);
    { hal_wifi_rx_stats_t st; hal_wifi_rx_stats(&st); assert(st.oversized == 1 && st.invalid == 0); }
    /* Ровно до границы буфера — ещё годится (24 + 0 + 0 + 11454 = 11478). */
    RX_ENV();
    memset(&D, 0, sizeof D); D.pkt_len = 11454; D.rate = V_DESC_RATE6M;
    RX_BUILD(0, D, NULL, beacon_hdr, 16); RX_HW(1);
    assert(hal_wifi_rx_poll(rx_cap, NULL, 16) == 1 && cap.n == 1);

    /* 74. Ошибки CRC/ICV доставляются с флагами; расшифровка: swdec=0 и enc != none. */
    RX_ENV();
    memset(&D, 0, sizeof D); D.pkt_len = 40; D.crc = 1; D.rate = V_DESC_RATE6M;
    RX_BUILD(0, D, NULL, beacon_hdr, 16);
    memset(&D, 0, sizeof D); D.pkt_len = 40; D.icv = 1; D.enc = 2; D.rate = V_DESC_RATE6M;
    RX_BUILD(1, D, NULL, beacon_hdr, 16);
    memset(&D, 0, sizeof D); D.pkt_len = 40; D.enc = 2; D.swdec = 1; D.rate = V_DESC_RATE6M;
    RX_BUILD(2, D, NULL, beacon_hdr, 16);
    memset(&D, 0, sizeof D); D.pkt_len = 40; D.enc = 0; D.rate = V_DESC_RATE6M;
    RX_BUILD(3, D, NULL, beacon_hdr, 16);
    RX_HW(4);
    assert(hal_wifi_rx_poll(rx_cap, NULL, 16) == 4 && cap.n == 4);
    assert(cap.f[0].crc_err && !cap.f[0].icv_err && !cap.f[0].decrypted);
    assert(!cap.f[1].crc_err && cap.f[1].icv_err && cap.f[1].decrypted);
    assert(!cap.f[2].decrypted && !cap.f[3].decrypted);
    { hal_wifi_rx_stats_t st; hal_wifi_rx_stats(&st); assert(st.crc_err == 1 && st.icv_err == 1 && st.frames == 4); }

    /* 75. Перенос через конец кольца и ограничение limit: идут 30, 31, 0, 1; limit 3, затем остаток. */
    RX_ENV();
    rtw8821ce_test_rx_set_rp(30);
    for (unsigned i = 0; i < 4; i++) {
        unsigned slot = (30 + i) % rtw8821ce_test_rx_ring_size();
        memset(&D, 0, sizeof D); D.pkt_len = 20 + i; D.rate = V_DESC_RATE6M;
        RX_BUILD(slot, D, NULL, beacon_hdr, 16);
        rtw8821ce_test_rx_set_tag_field(slot, (uint16_t)i);
    }
    RX_HW(2);
    assert(hal_wifi_rx_poll(rx_cap, NULL, 3) == 3 && cap.n == 3);
    assert(g_log[g_log_n - 1].a == V_RTK_PCI_RXBD_IDX_MPDUQ && g_log[g_log_n - 1].v == 1);   /* 30,31,0 -> следующий 1 */
    assert(cap.f[0].len == 20 && cap.f[1].len == 21 && cap.f[2].len == 22);
    assert(hal_wifi_rx_poll(rx_cap, NULL, 16) == 1 && cap.n == 4 && cap.f[3].len == 23);
    assert(g_log[g_log_n - 1].v == 2);
    assert(hal_wifi_rx_poll(rx_cap, NULL, 16) == 0);
    { hal_wifi_rx_stats_t st; hal_wifi_rx_stats(&st); assert(st.tag_errors == 0 && st.rp == 2 && st.tag == 4); }

    /* 76. Теги: несовпадение считается ошибкой, но кадр обрабатывается и счётчик тегов идёт дальше. */
    RX_ENV();
    for (unsigned i = 0; i < 3; i++) {
        memset(&D, 0, sizeof D); D.pkt_len = 40; D.rate = V_DESC_RATE6M;
        RX_BUILD(i, D, NULL, beacon_hdr, 16);
        rtw8821ce_test_rx_set_tag_field(i, (uint16_t)(i == 1 ? 77 : i));
    }
    RX_HW(3);
    assert(hal_wifi_rx_poll(rx_cap, NULL, 16) == 3 && cap.n == 3);
    { hal_wifi_rx_stats_t st; hal_wifi_rx_stats(&st); assert(st.tag_errors == 1 && st.tag == 3 && st.frames == 3); }
    for (unsigned i = 0; i < 3; i++) {                                    /* возвращённый карте буфер: тег сброшен */
        uint16_t bs, tg; uint32_t dm; rtw8821ce_test_rx_bd(i, &bs, &tg, &dm);
        assert(tg == 0 && bs == V_RX_BUF_SIZE && dm == rtw8821ce_test_rx_dma(i));
    }
    /* Тег доходит до RX_TAG_MAX и сворачивается в 0; в BD хранятся только 13 бит. */
    RX_ENV();
    rtw8821ce_test_rx_set_tag(V_RX_TAG_MAX - 1);
    memset(&D, 0, sizeof D); D.pkt_len = 40; D.rate = V_DESC_RATE6M;
    RX_BUILD(0, D, NULL, beacon_hdr, 16); RX_BUILD(1, D, NULL, beacon_hdr, 16);
    rtw8821ce_test_rx_set_tag_field(0, V_RX_TAG_MAX - 1); rtw8821ce_test_rx_set_tag_field(1, 0);
    RX_HW(2);
    assert(hal_wifi_rx_poll(rx_cap, NULL, 16) == 2);
    { hal_wifi_rx_stats_t st; hal_wifi_rx_stats(&st); assert(st.tag_errors == 0 && st.tag == 1); }

    /* 77. Состояния: не готово (-1), карта не отвечает (-2, индекс из одних единиц), обработчик NULL. */
    RX_ENV(); rtw8821ce_test_rx_set_ready(0);
    assert(hal_wifi_rx_poll(rx_cap, NULL, 16) == -1);
    RX_ENV();
    { uint32_t ones = 0xFFFFFFFFu; memcpy(g_regs + V_RTK_PCI_RXBD_IDX_MPDUQ, &ones, 4); }
    assert(hal_wifi_rx_poll(rx_cap, NULL, 16) == -2);
    { hal_wifi_rx_stats_t st; hal_wifi_rx_stats(&st); assert(st.bad_hw_index == 1 && st.elements == 0); }
    RX_ENV();
    memset(&D, 0, sizeof D); D.pkt_len = 40; D.rate = V_DESC_RATE6M; RX_BUILD(0, D, NULL, beacon_hdr, 16); RX_HW(1);
    assert(hal_wifi_rx_poll(NULL, NULL, 16) == 1);

    /* 78. После повторной инициализации колец приём сброшен и не готов, пока wifistart не завершён. */
    RX_ENV();
    memset(&D, 0, sizeof D); D.pkt_len = 40; D.rate = V_DESC_RATE6M; RX_BUILD(0, D, NULL, beacon_hdr, 16); RX_HW(1);
    assert(hal_wifi_rx_poll(rx_cap, NULL, 16) == 1);
    assert(rtw8821ce_test_init_rings(1) == 0);
    assert(hal_wifi_rx_poll(rx_cap, NULL, 16) == -1);
    { hal_wifi_rx_stats_t st; hal_wifi_rx_stats(&st); assert(st.rp == 0 && st.tag == 0 && !st.ready); }

    /* ================= Выбор канала (rtw8821c_set_channel) ================= */
    /* Эталон — модель выбора канала из tools/gen_rtw8821c_hw_vectors.py: число и хэш всех записей
     * (и пауз) по порядку, и значение RF18 после. */
    #define CH_RESET(rfe, s2, s5) do { \
        setup_card(0xC821); put_sys_cfg1((3u << 12) | (9u << 16)); \
        assert(hal_wifi_probe(&p) == 0 && p.mapped); \
        memset(&ch, 0, sizeof ch); mk.active = 0; ch.rf_mock = 1; \
        rtw8821ce_test_set_efuse_byte(0xCA, (uint8_t)(rfe)); \
        rtw8821ce_test_set_efuse_byte(0xC6, (uint8_t)(s2)); \
        rtw8821ce_test_set_efuse_byte(0xC7, (uint8_t)(s5)); \
        rtw8821ce_test_set_ch_param(V_CH_PARAM0, V_CH_PARAM1, V_CH_PARAM2); \
        for (unsigned k_ = 0; k_ < sizeof rf_init / sizeof rf_init[0]; k_++) \
            memcpy(g_regs + V_RF_BASE_A + 4 * rf_init[k_].addr, &rf_init[k_].val, 4); \
        rtw8821ce_test_rx_set_ready(1); g_log_n = 0; \
    } while (0)
    hal_wifi_channel_t cc;

    /* 79. Каждый канал из эталона: тот же порядок записей и значения, радио отвечает выбранным каналом. */
    for (unsigned i = 0; i < sizeof chan_vectors / sizeof chan_vectors[0]; i++) {
        CH_RESET(chan_vectors[i].rfe, chan_vectors[i].sw2g, chan_vectors[i].sw5g);
        assert(hal_wifi_set_channel(chan_vectors[i].ch, &cc) == 0);
        assert(g_log_n == chan_vectors[i].events);
        assert(log_hash() == chan_vectors[i].hash);
        assert(cc.channel == chan_vectors[i].ch && cc.band5 == (chan_vectors[i].ch > 14));
        assert(cc.rf18 == chan_vectors[i].rf18 && (cc.rf18 & 0xFFu) == chan_vectors[i].ch);
        assert(hal_wifi_current_channel() == chan_vectors[i].ch);
        assert(cc.rxpsel != 0xFFFFFFFFu);
        assert(((cc.rxpsel >> 28) & 1u) == (chan_vectors[i].ch <= 14 ? 1u : 0u));
    }

    /* 80. Отказы происходят ДО первой записи: не готов, недопустимый канал, чип молчит. */
    CH_RESET(0x02, 0, 0); rtw8821ce_test_rx_set_ready(0);
    assert(hal_wifi_set_channel(6, &cc) == -1 && g_log_n == 0);
    static const unsigned bad_ch[] = { 0, 15, 20, 35, 37, 38, 65, 68, 96, 101, 145, 148, 150, 178, 200, 1000 };
    for (unsigned i = 0; i < sizeof bad_ch / sizeof bad_ch[0]; i++) {
        CH_RESET(0x02, 0, 0);
        const unsigned before = hal_wifi_current_channel();
        assert(hal_wifi_set_channel(bad_ch[i], &cc) == -2);
        assert(g_log_n == 0 && hal_wifi_current_channel() == before && cc.channel == 0);   /* ничего не изменилось */
    }
    /* Все допустимые каналы принимаются. */
    { unsigned good = 0;
      for (unsigned c = 0; c < 220; c++) {
          CH_RESET(0x02, 0, 0);
          if (hal_wifi_set_channel(c, NULL) == 0) good++;
      }
      assert(good == 14 + 8 + 12 + 8); }                             /* 1..14, 36..64, 100..144, 149..177 */
    CH_RESET(0x02, 0, 0);
    { uint32_t ones = 0xFFFFFFFFu; memcpy(g_regs + 0x808, &ones, 4); }
    assert(hal_wifi_set_channel(6, &cc) == -3 && g_log_n == 0);

    /* 81. Повторная инициализация колец сбрасывает выбранный канал. */
    CH_RESET(0x02, 0, 0);
    assert(hal_wifi_set_channel(11, NULL) == 0 && hal_wifi_current_channel() == 11);
    assert(rtw8821ce_test_init_rings(1) == 0 && hal_wifi_current_channel() == 0);
    memset(&ch, 0, sizeof ch);

    /* ================= Оркестрация hal_wifi_start: стадии и коды ================= */
    static hal_wifi_start_status_t ss;
    static uint8_t ph2[512], ex2[512];
    static const uint8_t want_mac[6] = { 0x00, 0xE0, 0x4C, 0x12, 0x34, 0x56 };

    /* Окружение: карта, eFuse (кварц 42, RFE-байт, MAC), питание, прошивка, адреса DMA. */
    #define START_ENV(rfe_byte, with_mac) do { \
        setup_card(0xC821); put_sys_cfg1((3u << 12) | (9u << 16)); \
        assert(hal_wifi_probe(&p) == 0 && p.mapped); \
        memset(ph2, 0xFF, sizeof ph2); memset(ex2, 0xFF, sizeof ex2); \
        unsigned q2_ = 0; \
        { const uint8_t xt_[] = { 0xFF, 42 };            efuse_put(ph2, &q2_, ex2, 23, 0xE, xt_); } \
        { const uint8_t rf_[] = { (rfe_byte), 0xFF };    efuse_put(ph2, &q2_, ex2, 25, 0xD, rf_); } \
        if (with_mac) efuse_put(ph2, &q2_, ex2, 26, 0x8, want_mac); \
        memset(&ch, 0, sizeof ch); ch.pw_active = 1; ch.ef_active = 1; ch.mac_active = 1; memcpy(ch.ef_phy, ph2, 512); \
        memset(&mk, 0, sizeof mk); mk.active = 1; mk.bcn_valid = 1; mk.fw_boot = 1; mk.sec = -1; \
        for (int k_ = 0; k_ < 3; k_++) mk.total[k_] = tot[k_]; \
        memset(&vp, 0, sizeof vp); memset(&apic, 0, sizeof apic); apic.id = 3; \
        g_log_n = 0; memset(&ss, 0, sizeof ss); \
    } while (0)

    const unsigned fw_pages = chunks_of(tot[0]) + chunks_of(tot[1]) + chunks_of(tot[2]);
    const unsigned dma_calls_per_ring_init = 8 + 1 + rtw8821ce_test_rx_ring_size();   /* 8 TX + RX + буферы */

    /* 30. Полный успех, MSI работает: все стадии пройдены, прерывания карты размаскированы. */
    START_ENV(0x24, 1);
    assert(hal_wifi_start(&ss) == 0 && ss.failed_stage == 0);
    assert(ss.present && ss.efuse_ok && ss.mac_valid && memcmp(ss.mac, want_mac, 6) == 0);
    assert(ss.card_active && ss.dma_rings_ready && ss.firmware_downloaded && ss.firmware_ready);
    assert(ss.bb_domain_ready && ss.rf_domain_powered && ss.phy_tables_ready && ss.phy_error == 0);
    assert(ss.phy_rfe_full == 0x24 && ss.phy_pkg == 1 && ss.phy_crystal_cap == 42 && ss.phy_cut == 3);
    assert(ss.mac_domain_ready == 1 && ss.rx_path_ready == 1 && ss.mac_error == 0);   /* приём опросом готов */
    assert(ss.mac_rsvd_boundary == V_MAC_RSVD_BOUNDARY && ss.mac_pubq_pages == V_MAC_PUBQ_PAGES);
    assert(ss.mac_h2cq_addr == V_MAC_H2CQ_PAGE && ss.mac_reg_cr == V_MAC_CR_FINAL);
    assert(ss.mac_reg_txdma_map == V_MAC_PQMAP_FINAL && ss.mac_reg_rcr == V_MAC_RCR_FINAL);
    assert((ss.mac_reg_llt & 1u) == 0);
    assert(ss.msi_ready == 1 && ss.msi_error == 0 && apic.calls == 1 && apic.vector == 0x51);
    assert(g_log_n >= 3 && g_log_n <= LOG_MAX);
    assert(g_log[g_log_n - 3].w == 32 && g_log[g_log_n - 3].a == V_RTK_PCI_HIMR0 && g_log[g_log_n - 3].v == 0x400u);
    assert(g_log[g_log_n - 2].a == V_RTK_PCI_HIMR1 && g_log[g_log_n - 2].v == 0);
    assert(g_log[g_log_n - 1].a == V_RTK_PCI_HIMR3 && g_log[g_log_n - 1].v == 0x10000u);

    /* 31. MSI недоступен — ровно то, что случилось на ноутбуке (стадия 7, код 71): запуск
     *     теперь ЗАВЕРШАЕТСЯ успешно, прерывания карты остаются замаскированными. */
    START_ENV(0x24, 1); apic.rc = -1;
    assert(hal_wifi_start(&ss) == 0 && ss.failed_stage == 0);
    assert(ss.firmware_ready && ss.phy_tables_ready);
    assert(ss.msi_ready == 0 && ss.msi_error == -1);
    assert(g_log[g_log_n - 3].a == V_RTK_PCI_HIMR0 && g_log[g_log_n - 3].v == 0);
    assert(g_log[g_log_n - 2].a == V_RTK_PCI_HIMR1 && g_log[g_log_n - 2].v == 0);
    assert(g_log[g_log_n - 1].a == V_RTK_PCI_HIMR3 && g_log[g_log_n - 1].v == 0);

    /* 32. У карты нет MSI capability / списка capability: тоже не отказ, причина в статусе. */
    START_ENV(0x24, 1); g_cfg[0x50 / 4] = 0x00000009u;         /* вместо MSI — другая capability */
    assert(hal_wifi_start(&ss) == 0 && ss.msi_ready == 0 && ss.msi_error == -3);
    START_ENV(0x24, 1); g_cfg[0x04 / 4] &= 0x0000FFFFu;        /* нет списка capability */
    assert(hal_wifi_start(&ss) == 0 && ss.msi_ready == 0 && ss.msi_error == -2);

    /* 33. Стадия 1 (prepare): код = −10 + код prepare; −11, если нет MAC. */
    START_ENV(0x24, 1); g_present = 0;
    assert(hal_wifi_start(&ss) == -12 && ss.failed_stage == 1);
    START_ENV(0x24, 0);
    assert(hal_wifi_start(&ss) == -11 && ss.failed_stage == 1 && !ss.mac_valid && ss.efuse_ok);
    START_ENV(0x24, 1); put_sys_cfg1(0xFFFFFFFFu);
    assert(hal_wifi_start(&ss) == -13 && ss.failed_stage == 1);
    START_ENV(0x24, 1); ch.ef_never_ready = 1;
    assert(hal_wifi_start(&ss) == -14 && ss.failed_stage == 1);
    START_ENV(0x24, 1);                                        /* карта eFuse с блоком 64: не помещается */
    memset(ch.ef_phy, 0xFF, 512); ch.ef_phy[0] = 0x0F; ch.ef_phy[1] = 0x80; memset(ch.ef_phy + 2, 0x11, 8);
    assert(hal_wifi_start(&ss) == -15 && ss.failed_stage == 1);

    /* 34. Стадия 2 (питание): −20 + код. */
    START_ENV(0x24, 1); ch.pw_no_ready = 1;
    assert(hal_wifi_start(&ss) == -21 && ss.failed_stage == 2 && !ss.card_active);
    START_ENV(0x24, 1); ch.pw_stuck_on = 1;
    assert(hal_wifi_start(&ss) == -22 && ss.failed_stage == 2);
    START_ENV(0x24, 1); ch.pw_dead_at_end = 1;
    assert(hal_wifi_start(&ss) == -23 && ss.failed_stage == 2);

    /* 35. Стадия 3 (кольца до прошивки): −30 + код; питание уже включено. */
    START_ENV(0x24, 1); vp.fail_at = 1;
    assert(hal_wifi_start(&ss) == -31 && ss.failed_stage == 3 && ss.card_active && !ss.dma_rings_ready);
    START_ENV(0x24, 1); vp.misalign_at = 1;
    assert(hal_wifi_start(&ss) == -32 && ss.failed_stage == 3);
    START_ENV(0x24, 1); vp.fail_at = 9;                        /* 9-й адрес — кольцо RX */
    assert(hal_wifi_start(&ss) == -33 && ss.failed_stage == 3);
    START_ENV(0x24, 1); vp.fail_at = 10;                       /* 10-й — первый буфер RX */
    assert(hal_wifi_start(&ss) == -34 && ss.failed_stage == 3);
    START_ENV(0x24, 1); vp.misalign_at = 10;
    assert(hal_wifi_start(&ss) == -35 && ss.failed_stage == 3);

    /* 36. Стадия 4 (прошивка): −40 + код; в статусе причина. Первый случай — как на ноутбуке
     *     («stage 4 (code 42)»). */
    START_ENV(0x24, 1); mk.bcn_valid = 0;
    assert(hal_wifi_start(&ss) == -42 && ss.failed_stage == 4 && ss.dma_rings_ready && !ss.firmware_downloaded);
    assert(ss.fw_fail_step == 1 && ss.fw_fail_sub == -3 && ss.fw_fail_section == 0 && ss.fw_fail_offset == 0);
    START_ENV(0x24, 1); mk.sts_always = 1;
    assert(hal_wifi_start(&ss) == -42 && ss.fw_fail_step == 3 && ss.fw_fail_sub == -3);
    START_ENV(0x24, 1); mk.fw_boot = 0;
    assert(hal_wifi_start(&ss) == -44 && ss.failed_stage == 4 && ss.fw_fail_step == 5 && ss.fw_fail_sub == -4);

    /* 37. Стадия 5 (кольца после прошивки): первый адрес второго прохода. */
    START_ENV(0x24, 1); vp.fail_at = dma_calls_per_ring_init + fw_pages + 1;
    assert(hal_wifi_start(&ss) == -51 && ss.failed_stage == 5 && ss.firmware_downloaded);

    /* 37б. Стадия 6 (MAC init): −60 + код; прошивка и кольца уже готовы, PHY ещё не трогали. */
    START_ENV(0x24, 1); ch.llt_stuck = 1;
    assert(hal_wifi_start(&ss) == -62 && ss.failed_stage == 6 && ss.mac_error == -2);
    assert(ss.firmware_downloaded && ss.dma_rings_ready && !ss.mac_domain_ready && ss.phy_cfg_count == 0);
    assert(ss.mac_rsvd_boundary == V_MAC_RSVD_BOUNDARY && (ss.mac_reg_llt & 1u) == 1u);
    START_ENV(0x24, 1); ch.h2c_busy = 1;
    assert(hal_wifi_start(&ss) == -63 && ss.failed_stage == 6 && ss.mac_error == -3 && !ss.mac_domain_ready);

    /* 38. Стадия 7 (PHY/RF): −70 + код PHY, причина в phy_error. */
    START_ENV(0x03, 1);                                        /* RFE 3 не поддерживается */
    assert(hal_wifi_start(&ss) == -72 && ss.failed_stage == 7 && ss.phy_error == HAL_WIFI_PHY_E_RFE);
    assert(!ss.phy_tables_ready && ss.firmware_downloaded && ss.phy_cfg_count == 0 && ss.mac_domain_ready);
    START_ENV(0x24, 1); put_sys_cfg1((3u << 12) | (9u << 16) | (1u << 27));    /* 2T2R */
    assert(hal_wifi_start(&ss) == -73 && ss.failed_stage == 7 && ss.phy_error == HAL_WIFI_PHY_E_RFTYPE);

    mk.active = 0; memset(&ch, 0, sizeof ch); memset(&vp, 0, sizeof vp);

    /* ================= Остальные отказы загрузки прошивки ================= */
    /* 39. DDMA не освобождается до запуска (sub -1) и после запуска (sub -2). */
    FW_MOCK_RESET(1, 0, 1); mk.ddma_busy = 1;
    assert(rtw8821ce_test_firmware_download() == -2);
    rtw8821ce_test_fw_diag(&d_sec, &d_step, &d_sub, &d_off);
    assert(d_sec == 0 && d_step == 2 && d_sub == -1 && d_off == 0 && mk.chunks[0] == 0);
    FW_MOCK_RESET(1, 0, 1); mk.ddma_stuck = 1;
    assert(rtw8821ce_test_firmware_download() == -2);
    rtw8821ce_test_fw_diag(&d_sec, &d_step, &d_sub, &d_off);
    assert(d_sec == 0 && d_step == 2 && d_sub == -2 && d_off == 0 && mk.chunks[0] == 1);

    /* 40. Все секции переданы, но флаги CHKSUM_OK не читаются: отказ -3, шаг «флаги MCU». */
    FW_MOCK_RESET(1, 0, 1); mk.hide_chksum_ok = 1;
    assert(rtw8821ce_test_firmware_download() == -3);
    rtw8821ce_test_fw_diag(&d_sec, &d_step, &d_sub, &d_off);
    assert(d_step == 4 && d_sub == -3);
    mk.active = 0;

    /* ================= Кольца DMA: регистры и адреса как в rtw88 (pci.h) ================= */
    static const uint32_t tx_desa[8] = { V_RTK_PCI_TXBD_DESA_BCNQ, V_RTK_PCI_TXBD_DESA_H2CQ,
        V_RTK_PCI_TXBD_DESA_MGMTQ, V_RTK_PCI_TXBD_DESA_VOQ, V_RTK_PCI_TXBD_DESA_VIQ,
        V_RTK_PCI_TXBD_DESA_BEQ, V_RTK_PCI_TXBD_DESA_BKQ, V_RTK_PCI_TXBD_DESA_HI0Q };
    static const uint32_t tx_num[8] = { 0, V_RTK_PCI_TXBD_NUM_H2CQ, V_RTK_PCI_TXBD_NUM_MGMTQ,
        V_RTK_PCI_TXBD_NUM_VOQ, V_RTK_PCI_TXBD_NUM_VIQ, V_RTK_PCI_TXBD_NUM_BEQ,
        V_RTK_PCI_TXBD_NUM_BKQ, V_RTK_PCI_TXBD_NUM_HI0Q };
    struct { unsigned w; uint32_t a, v; } exr[64];
    unsigned nr;
    #define RING_RESET() do { \
        setup_card(0xC821); put_sys_cfg1((3u << 12) | (9u << 16)); \
        assert(hal_wifi_probe(&p) == 0 && p.mapped); \
        memset(&vp, 0, sizeof vp); mk.active = 0; memset(&ch, 0, sizeof ch); g_log_n = 0; \
        rtw8821ce_test_dirty_rings(); \
    } while (0)
    #define RING_EXPECT(after_fw) do { \
        nr = 0; \
        exr[nr].w = 8;  exr[nr].a = V_RTK_PCI_CTRL + 3; exr[nr++].v = 0xF7; \
        for (unsigned q_ = 0; q_ < 8; q_++) { \
            exr[nr].w = 32; exr[nr].a = tx_desa[q_]; exr[nr++].v = (uint32_t)vp_addr(q_); \
            if (tx_num[q_]) { exr[nr].w = 16; exr[nr].a = tx_num[q_]; exr[nr++].v = rtw8821ce_test_tx_ring_size(); } \
        } \
        exr[nr].w = 32; exr[nr].a = V_RTK_PCI_RXBD_DESA_MPDUQ; exr[nr++].v = (uint32_t)vp_addr(8); \
        exr[nr].w = 16; exr[nr].a = V_RTK_PCI_RXBD_NUM_MPDUQ;  exr[nr++].v = rtw8821ce_test_rx_ring_size(); \
        exr[nr].w = 32; exr[nr].a = V_RTK_PCI_TXBD_RWPTR_CLR;  exr[nr++].v = 0xFFFFFFFFu; \
        exr[nr].w = 32; exr[nr].a = V_RTK_PCI_TXBD_H2CQ_CSR; \
            exr[nr++].v = V_BIT_CLR_H2CQ_HOST_IDX | V_BIT_CLR_H2CQ_HW_IDX; \
        if (after_fw) { exr[nr].w = 32; exr[nr].a = V_RTK_PCI_CTRL; \
            exr[nr++].v = (0xF7u << 24) | V_BIT_RST_TRXDMA_INTF | V_BIT_RX_TAG_EN; } \
    } while (0)
    #define RING_CHECK(n) do { assert(g_log_n == (n)); \
        for (unsigned q_ = 0; q_ < (n); q_++) \
            assert(g_log[q_].w == exr[q_].w && g_log[q_].a == exr[q_].a && g_log[q_].v == exr[q_].v); \
    } while (0)

    /* 41. До прошивки: порядок и значения записей, дескрипторы RX и очистка TX. */
    RING_RESET();
    assert(rtw8821ce_test_init_rings(0) == 0);
    RING_EXPECT(0); RING_CHECK(nr);
    assert(rtw8821ce_test_tx_rings_zero());
    for (unsigned i = 0; i < rtw8821ce_test_rx_ring_size(); i++) {
        uint16_t bs; uint32_t dm;
        rtw8821ce_test_rx_ring(i, &bs, &dm);
        assert(bs == rtw8821ce_test_rx_buf_size() && dm == (uint32_t)vp_addr(9 + i));
    }

    /* 42. После прошивки: то же + сброс интерфейса TRx DMA и RX tag (старший байт 0xF7, записанный
     *     в начале, сохраняется: запись идёт как чтение-изменение-запись). */
    RING_RESET();
    assert(rtw8821ce_test_init_rings(1) == 0);
    RING_EXPECT(1); RING_CHECK(nr);

    /* 43. Отказы на каждом шаге: код и ПРЕКРАЩЕНИЕ записей (после отказа в регистры ничего не пишется). */
    RING_RESET(); vp.fail_at = 3;                              /* третье кольцо TX */
    assert(rtw8821ce_test_init_rings(0) == -1);
    RING_EXPECT(0); assert(g_log_n == 1 + 1 + 2);              /* CTRL, кольцо 0 (без счётчика), кольцо 1 */
    RING_CHECK(g_log_n);
    RING_RESET(); vp.misalign_at = 1;
    assert(rtw8821ce_test_init_rings(0) == -2 && g_log_n == 1);
    RING_RESET(); vp.fail_at = 9;
    assert(rtw8821ce_test_init_rings(0) == -3 && g_log_n == 1 + 1 + 7 * 2);
    RING_RESET(); vp.fail_at = 20;
    assert(rtw8821ce_test_init_rings(0) == -4);
    RING_EXPECT(0); assert(g_log_n == nr - 2);                 /* дошли до буферов, но без RWPTR_CLR и CSR */
    RING_RESET(); vp.misalign_at = 20;
    assert(rtw8821ce_test_init_rings(0) == -5 && g_log_n == nr - 2);

    /* ================= MSI: раскладка capability ================= */
    #define MSI_ENV() do { setup_card(0xC821); memset(&apic, 0, sizeof apic); apic.id = 0x12; } while (0)
    int msi_ready;

    /* 44. 32-битный MSI: адрес с APIC ID, вектор в младшей половине данных (старшая цела),
     *     «число сообщений» сброшено в 1, MSI включён, INTx выключен. */
    MSI_ENV(); g_cfg[0x50 / 4] = (0x0070u << 16) | 0x0005u; g_cfg[0x58 / 4] = 0xCAFE5555u;
    g_cfg[0x04 / 4] = (0x0010u << 16) | 0x0006u;               /* INTx разрешён: бит 10 снят */
    assert(rtw8821ce_test_enable_msi(2, 0, 0, &msi_ready) == 0 && msi_ready == 1);
    assert(apic.calls == 1 && apic.vector == 0x51);
    assert(g_cfg[0x54 / 4] == (0xFEE00000u | (0x12u << 12)));
    assert(g_cfg[0x58 / 4] == 0xCAFE0051u);
    assert(g_cfg[0x50 / 4] == ((0x0001u << 16) | 0x0005u));
    assert((g_cfg[0x04 / 4] & 0xFFFFu) == (0x0006u | 0x0400u) && (g_cfg[0x04 / 4] >> 16) == 0x0010u);

    /* 45. 64-битный MSI: старший адрес обнулён, данные на +12. */
    MSI_ENV(); g_cfg[0x50 / 4] = (0x0080u << 16) | 0x0005u;
    g_cfg[0x58 / 4] = 0xDEADBEEFu; g_cfg[0x5C / 4] = 0xBEEF1234u;
    assert(rtw8821ce_test_enable_msi(2, 0, 0, &msi_ready) == 0 && msi_ready == 1);
    assert(g_cfg[0x54 / 4] == (0xFEE00000u | (0x12u << 12)) && g_cfg[0x58 / 4] == 0);
    assert(g_cfg[0x5C / 4] == 0xBEEF0051u && g_cfg[0x50 / 4] == ((0x0081u << 16) | 0x0005u));

    /* 46. MSI не в начале списка: PM -> чужая capability -> MSI. Низкая часть заголовка (id, next) цела. */
    MSI_ENV(); g_cfg[0x40 / 4] = (0x48u << 8) | 0x01u; g_cfg[0x48 / 4] = (0x50u << 8) | 0x10u;
    g_cfg[0x50 / 4] = (0x0000u << 16) | 0x0005u;
    assert(rtw8821ce_test_enable_msi(2, 0, 0, &msi_ready) == 0 && msi_ready == 1);
    assert(g_cfg[0x50 / 4] == ((0x0001u << 16) | 0x0005u) && g_cfg[0x48 / 4] == ((0x50u << 8) | 0x10u));

    /* 47. Отказы: нет подготовки APIC (-1), нет списка capability (-2), нет MSI или петля (-3).
     *     При отказе конфигурация карты НЕ меняется. */
    MSI_ENV(); apic.rc = -1;
    { uint32_t snap[64]; memcpy(snap, g_cfg, sizeof snap);
      assert(rtw8821ce_test_enable_msi(2, 0, 0, &msi_ready) == -1 && msi_ready == 0);
      assert(memcmp(snap, g_cfg, sizeof snap) == 0); }
    MSI_ENV(); g_cfg[0x04 / 4] &= 0x0000FFFFu;
    assert(rtw8821ce_test_enable_msi(2, 0, 0, &msi_ready) == -2 && msi_ready == 0);
    MSI_ENV(); g_cfg[0x50 / 4] = 0x00000009u;                  /* вместо MSI другая capability */
    { uint32_t snap[64]; memcpy(snap, g_cfg, sizeof snap);
      assert(rtw8821ce_test_enable_msi(2, 0, 0, &msi_ready) == -3 && msi_ready == 0);
      assert(memcmp(snap, g_cfg, sizeof snap) == 0); }
    MSI_ENV(); g_cfg[0x40 / 4] = (0x40u << 8) | 0x01u;         /* список ссылается сам на себя */
    assert(rtw8821ce_test_enable_msi(2, 0, 0, &msi_ready) == -3);

    /* ================= Прерывания ================= */
    {
        uint32_t i0, t0, f0, i1, t1, f1;
        #define IRQ_SET(h0, h1, h3) do { \
            uint32_t a_ = (h0), b_ = (h1), c_ = (h3); \
            setup_card(0xC821); put_sys_cfg1((3u << 12) | (9u << 16)); \
            assert(hal_wifi_probe(&p) == 0 && p.mapped); \
            memcpy(g_regs + V_RTK_PCI_HISR0, &a_, 4); memcpy(g_regs + V_RTK_PCI_HISR1, &b_, 4); \
            memcpy(g_regs + V_RTK_PCI_HISR3, &c_, 4); \
            g_log_n = 0; rtw8821ce_test_irq_counts(&i0, &t0, &f0); \
            hal_wifi_irq_dispatch(); rtw8821ce_test_irq_counts(&i1, &t1, &f1); \
        } while (0)

        /* 48. Событие прошивки (бит 10 HISR0): подтверждается записью того же значения. */
        IRQ_SET(0x400u, 0, 0);
        assert(i1 - i0 == 1 && t1 - t0 == 0 && f1 - f0 == 1);
        assert(g_log_n == 1 && g_log[0].w == 32 && g_log[0].a == V_RTK_PCI_HISR0 && g_log[0].v == 0x400u);
        /* 49. Завершение TX (биты 2..7) и событие прошивки вместе. */
        IRQ_SET(0x4FCu, 0, 0);
        assert(i1 - i0 == 1 && t1 - t0 == 1 && f1 - f0 == 1);
        IRQ_SET(0x4u, 0, 0);
        assert(i1 - i0 == 1 && t1 - t0 == 1 && f1 - f0 == 0);
        IRQ_SET(0x80u, 0, 0);                                    /* самый старший бит маски 0xFC */
        assert(i1 - i0 == 1 && t1 - t0 == 1);
        IRQ_SET(0x100u, 0, 0);                                   /* вне маски: считается, но не TX */
        assert(i1 - i0 == 1 && t1 - t0 == 0 && f1 - f0 == 0);
        IRQ_SET(0x2u, 0, 0);                                     /* бит 1 тоже вне маски */
        assert(i1 - i0 == 1 && t1 - t0 == 0);
        /* 50. HISR1 и HISR3: бит 16 HISR3 — событие прошивки, остальные биты только считаются. */
        IRQ_SET(0, 0x5u, 0);
        assert(i1 - i0 == 1 && f1 - f0 == 0 && g_log_n == 1 && g_log[0].a == V_RTK_PCI_HISR1);
        IRQ_SET(0, 0, 0x10000u);
        assert(i1 - i0 == 1 && f1 - f0 == 1 && g_log[0].a == V_RTK_PCI_HISR3 && g_log[0].v == 0x10000u);
        IRQ_SET(0, 0, 0x2u);
        assert(i1 - i0 == 1 && f1 - f0 == 0);
        /* 51. Все три сразу — три подтверждения в порядке 0, 1, 3. */
        IRQ_SET(0x400u, 0x1u, 0x10000u);
        assert(i1 - i0 == 3 && f1 - f0 == 2 && g_log_n == 3);
        assert(g_log[0].a == V_RTK_PCI_HISR0 && g_log[1].a == V_RTK_PCI_HISR1 && g_log[2].a == V_RTK_PCI_HISR3);
        /* 52. Нет событий или чип не отвечает (все единицы) — ничего не подтверждается. */
        IRQ_SET(0, 0, 0);
        assert(i1 == i0 && g_log_n == 0);
        IRQ_SET(0xFFFFFFFFu, 0xFFFFFFFFu, 0xFFFFFFFFu);
        assert(i1 == i0 && t1 == t0 && f1 == f0 && g_log_n == 0);
    }

    /* ================= Чтение физической eFuse: регистры ================= */
    /* 53. 512 чтений: адрес в битах 8..17, флаг готовности сброшен; доступ и LDO возвращаются. */
    setup_card(0xC821); put_sys_cfg1((3u << 12) | (9u << 16));
    assert(hal_wifi_probe(&p) == 0 && p.mapped);
    memset(&ch, 0, sizeof ch); ch.ef_active = 1;
    for (unsigned i = 0; i < 512; i++) ch.ef_phy[i] = (uint8_t)(i * 7 + 3);
    g_regs[0x37] = 0xA5; g_log_n = 0;
    { static uint8_t got[512];
      assert(rtw8821ce_test_read_physical_efuse(got) == 0 && memcmp(got, ch.ef_phy, 512) == 0); }
    assert(g_log_n == 2 + 512 + 2);
    assert(g_log[0].w == 8 && g_log[0].a == 0xCF && g_log[0].v == 0x69);
    assert(g_log[1].w == 8 && g_log[1].a == 0x37 && g_log[1].v == 0x25);              /* бит 7 LDO снят */
    for (unsigned i = 0; i < 512; i++) {
        assert(g_log[2 + i].w == 32 && g_log[2 + i].a == 0x30);
        assert(((g_log[2 + i].v >> 8) & 0x3FFu) == i && !(g_log[2 + i].v & (1u << 31)));
    }
    assert(g_log[514].a == 0xCF && g_log[514].v == 0 && g_log[515].a == 0x37 && g_log[515].v == 0xA5);
    /* 54. Флаг готовности не приходит: отказ -1, но доступ выключен и LDO возвращён. */
    ch.ef_never_ready = 1; g_regs[0x37] = 0xA5; g_log_n = 0;
    { static uint8_t got[512]; assert(rtw8821ce_test_read_physical_efuse(got) == -1); }
    assert(g_log_n == 2 + 1 + 2 && g_log[3].a == 0xCF && g_log[3].v == 0 && g_log[4].a == 0x37 && g_log[4].v == 0xA5);
    memset(&ch, 0, sizeof ch);

    /* ================= hal_wifi_prepare: состояние PCI и достоверность MAC ================= */
    #define PREP_ENV(macp) do { \
        setup_card(0xC821); put_sys_cfg1((3u << 12) | (9u << 16)); \
        memset(ph2, 0xFF, sizeof ph2); memset(ex2, 0xFF, sizeof ex2); unsigned q3_ = 0; \
        const uint8_t *mp_ = (macp); if (mp_) efuse_put(ph2, &q3_, ex2, 26, 0x8, mp_); \
        memset(&ch, 0, sizeof ch); ch.ef_active = 1; memcpy(ch.ef_phy, ph2, 512); \
        mk.active = 0; g_log_n = 0; \
    } while (0)
    hal_wifi_init_t pi;

    /* 55. Карта в D3hot с PME и без доступа к памяти: переводится в D0, включаются память и DMA. */
    PREP_ENV(want_mac); g_cfg[0x44 / 4] = 0x00008003u;
    g_cfg[0x04 / 4] = (0x0010u << 16) | 0x0000u;               /* ни память, ни Bus Master не включены */
    assert(hal_wifi_prepare(&pi) == 0);
    assert(pi.present && pi.pci_enabled && pi.mmio_ready && pi.efuse_read && pi.efuse_bytes == 512);
    assert(pi.mac_valid && memcmp(pi.mac, want_mac, 6) == 0 && pi.power_state == 0);
    assert((g_cfg[0x44 / 4] & 3u) == 0);
    assert((g_cfg[0x04 / 4] & 0xFFFFu) == 0x0006u);             /* Memory Space + Bus Master */
    /* 56. Уже в D0: регистр питания не трогаем. */
    PREP_ENV(want_mac); g_cfg[0x44 / 4] = 0x12340000u;
    assert(hal_wifi_prepare(&pi) == 0 && g_cfg[0x44 / 4] == 0x12340000u);
    /* 57. Нет PM capability или петля в списке: не отказ. */
    PREP_ENV(want_mac); g_cfg[0x40 / 4] = (0x40u << 8) | 0x09u;
    assert(hal_wifi_prepare(&pi) == 0 && pi.efuse_read);
    PREP_ENV(want_mac); g_cfg[0x04 / 4] &= 0x0000FFFFu;
    assert(hal_wifi_prepare(&pi) == 0 && pi.efuse_read);
    /* 57б. PM capability не первая в списке: цепочка id 9 (0x40) -> PM (0x48), PMCSR на 0x4C. */
    PREP_ENV(want_mac);
    g_cfg[0x40 / 4] = (0x48u << 8) | 0x09u; g_cfg[0x48 / 4] = (0x50u << 8) | 0x01u; g_cfg[0x4C / 4] = 0x00000003u;
    assert(hal_wifi_prepare(&pi) == 0 && pi.efuse_read && (g_cfg[0x4C / 4] & 3u) == 0);
    /* 58. BAR2 по другому адресу — окно MMIO отображается заново; сбой отображения — отказ. */
    PREP_ENV(want_mac); g_cfg[0x18 / 4] = 0x45670004u; g_cfg[0x1C / 4] = 0;
    assert(hal_wifi_prepare(&pi) == 0 && pi.efuse_read);
    PREP_ENV(want_mac); g_cfg[0x18 / 4] = 0x46780004u; g_cfg[0x1C / 4] = 0; g_map_fail = 1;
    assert(hal_wifi_prepare(&pi) == -2 && !pi.present);
    g_map_fail = 0;
    /* 59. BAR2 — порты ввода-вывода или не назначен: отказ. */
    PREP_ENV(want_mac); g_cfg[0x18 / 4] = 0x0000E001u;
    assert(hal_wifi_prepare(&pi) == -2 && !pi.present);
    PREP_ENV(want_mac); g_cfg[0x18 / 4] = 0x4u; g_cfg[0x1C / 4] = 0;
    assert(hal_wifi_prepare(&pi) == -2);
    /* 60. Достоверность MAC: нулевой, из одних 0xFF, групповой (бит 0 первого байта) — недостоверны. */
    { const uint8_t zero[6] = { 0 }, multi[6] = { 0x01, 0xE0, 0x4C, 0x12, 0x34, 0x56 };
      PREP_ENV(zero);  assert(hal_wifi_prepare(&pi) == 0 && pi.efuse_read && !pi.mac_valid);
      PREP_ENV(NULL);  assert(hal_wifi_prepare(&pi) == 0 && pi.efuse_read && !pi.mac_valid && pi.mac[0] == 0xFF);
      PREP_ENV(multi); assert(hal_wifi_prepare(&pi) == 0 && !pi.mac_valid);
      PREP_ENV(want_mac); assert(hal_wifi_prepare(&pi) == 0 && pi.mac_valid); }
    /* 61. NULL и «чип не отвечает». */
    assert(hal_wifi_prepare(NULL) == -1);
    PREP_ENV(want_mac); put_sys_cfg1(0xFFFFFFFFu);
    assert(hal_wifi_prepare(&pi) == -3 && pi.present && pi.pci_enabled && !pi.mmio_ready);
    memset(&ch, 0, sizeof ch);

    printf("RTW8821CE PROBE TEST: ALL OK\n");
    return 0;
}
