/* hal/hal_wifi_probe.h — discovery/preparation/start API for RTL8821CE.
 * The probe API is passive; prepare reads PCI/eFuse state; start performs the
 * PCIe card power sequence, firmware upload, ring setup and MSI preparation.
 * See docs/RTL8821CE.md for limitations and hardware-validation status.
 */
#ifndef HAL_WIFI_PROBE_H
#define HAL_WIFI_PROBE_H

#include <stdint.h>

typedef struct {
    int      found;              /* 1: найдено устройство 10ec:b821 или 10ec:c821 */
    uint8_t  bus, dev, func;
    uint16_t device_id;
    uint16_t pci_cmd;            /* регистр Command до наших изменений */
    int      mem_enabled_by_us;  /* 1: бит Memory Space был выключен, мы его включили */
    int      pm_state;           /* состояние питания PCI: 0..3 = D0..D3hot, -1 — нет capability */
    int      bar_is_mem;         /* BAR2 — память (а не порты ввода-вывода) */
    uint64_t bar2;               /* физический адрес BAR2 */
    int      mapped;             /* BAR2 удалось отобразить в память ядра */
    int      regs_ok;            /* регистры отвечают (значение не 0 и не 0xFFFFFFFF) */
    uint32_t sys_cfg1;           /* REG_SYS_CFG1 (0xF0), «сырое» значение */
    unsigned cut;                /* ревизия кристалла: 0 = A, 1 = B, ... */
    unsigned vendor;             /* поле VENDOR_ID регистра */
    int      mp_chip;            /* 1: серийный чип (не тестовый) */
    int      rf_2t2r;            /* 1: 2T2R, 0: 1T1R */
    int      ldo;                /* бит LDO */
} hal_wifi_probe_t;

/* Возвращает 0, если проверка выполнена (результат — в out, смотреть found),
 * и -1, если в этой сборке драйвера нет. */
int hal_wifi_probe(hal_wifi_probe_t *out);

/* Подготовка RTL8821CE для следующих этапов. Выполняет только безопасные
 * PCIe/PM операции и чтение физической eFuse; не включает RF и не запускает
 * DMA до загрузки firmware и полной инициализации MAC. */
typedef struct {
    int present;
    int power_state;
    int pci_enabled;
    int mmio_ready;
    int efuse_read;
    int mac_valid;
    uint8_t mac[6];
    uint16_t efuse_bytes;
} hal_wifi_init_t;

int hal_wifi_prepare(hal_wifi_init_t *out);

/* Embedded RTL8821C firmware metadata. Validation does not imply upload. */
typedef struct {
    uint16_t signature, version;
    uint8_t subversion, subindex;
    uint8_t month, day, hour, minute;
    uint16_t year;
    uint8_t mem_usage;
    uint32_t dmem_size, imem_size, emem_size;
    uint32_t dmem_addr, imem_addr, emem_addr;
    uint32_t image_size;
} hal_wifi_fw_info_t;

int hal_wifi_firmware_info(hal_wifi_fw_info_t *out);

/* Results from the hardware start sequence. A successful firmware start is
 * deliberately distinct from a fully operational 802.11 interface: the
 * latter also requires the RTL8821C PHY parameter tables and RX packet path. */
typedef struct {
    int present;
    int efuse_ok;
    int mac_valid;
    uint8_t mac[6];
    int card_active;
    int firmware_downloaded;
    int firmware_ready;
    int dma_rings_ready;
    int msi_ready;
    int mac_domain_ready;
    int bb_domain_ready;
    int rf_domain_powered;
    int phy_tables_ready;
    int rx_path_ready;
    uint32_t irq_count;
    uint32_t tx_done_count;
    uint32_t fw_event_count;
    int failed_stage;
    /* Инициализация MAC (стадия 6, rtw_mac_init). */
    int      mac_error;        /* 0, -1 раскладка страниц, -2 AUTO_LLT не завершился, -3 очередь H2C не пуста */
    uint16_t mac_rsvd_boundary; /* первая страница резерва (460 у RTL8821C) */
    uint16_t mac_pubq_pages;   /* страниц в общей очереди */
    uint16_t mac_h2cq_addr;    /* страница очереди H2C */
    uint16_t mac_reg_cr;       /* REG_CR после инициализации: ожидается 0x..FF (TRX включены) */
    uint16_t mac_reg_txdma_map; /* REG_TXDMA_PQ_MAP */
    uint32_t mac_reg_llt;      /* REG_AUTO_LLT_V1: бит 0 должен быть сброшен */
    uint32_t mac_reg_rcr;      /* REG_RCR: фильтр приёма */
    int msi_error;             /* 0, либо -1 нет подготовки APIC, -2 нет списка capability, -3 нет MSI capability */
    /* Диагностика отказа загрузки прошивки (стадия 4). */
    uint8_t  fw_fail_section;  /* 0 DMEM, 1 IMEM, 2 EMEM */
    uint8_t  fw_fail_step;     /* 1 страница, 2 DDMA, 3 сумма секции, 4 флаги MCU, 5 готовность FW, 6 образ */
    int8_t   fw_fail_sub;
    uint8_t  fw_reg_bcn_work;
    uint32_t fw_fail_offset;   /* смещение внутри секции */
    uint16_t fw_reg_fifopage2; /* REG_FIFOPAGE_CTRL_2 в момент отказа */
    uint16_t fw_bd_psb_len;    /* psb_len первого дескриптора BCN */
    uint32_t fw_reg_ddma;      /* REG_DDMA_CH0CTRL */
    uint32_t fw_reg_mcufw;     /* REG_MCUFW_CTRL */
    uint32_t fw_reg_dbg7;      /* REG_FW_DBG7 */
    /* Диагностика инициализации PHY/RF (rtw8821c_phy_set_param). */
    int      phy_error;        /* 0 или HAL_WIFI_PHY_E_* */
    uint8_t  phy_cut;          /* ревизия кристалла: 0 = A ... 3 = D */
    uint8_t  phy_pkg;          /* тип корпуса из eFuse (RFE bit5) */
    uint8_t  phy_rfe_full;     /* байт RFE option из eFuse (0xCA) целиком */
    uint8_t  phy_crystal_cap;  /* подстройка кварца, 0..63 */
    uint32_t phy_cfg_count;    /* записей в регистры/RF из таблиц MAC+BB+AGC+RF */
} hal_wifi_start_status_t;

/* Коды ошибок инициализации PHY (поле phy_error). */
#define HAL_WIFI_PHY_E_NOEFUSE   -1   /* логическая eFuse не разобрана */
#define HAL_WIFI_PHY_E_RFE       -2   /* RFE option не поддерживается (разрешены 0, 2, 4, 6) */
#define HAL_WIFI_PHY_E_RFTYPE    -3   /* чип не 1T1R: таблицы только для одного RF-пути */
#define HAL_WIFI_PHY_E_NORESP    -4   /* после включения BB/RF регистры не отвечают */

int hal_wifi_start(hal_wifi_start_status_t *out);
void hal_wifi_irq_dispatch(void);


/* ---- Приём кадров из кольца RX (опросом) ---- */
typedef struct {
    const uint8_t *data;      /* кадр 802.11 с FCS (или тело C2H); действителен только в обработчике */
    uint16_t len;             /* pkt_len из дескриптора (для 802.11 включает FCS) */
    uint8_t  rate;            /* скорость дескриптора (DESC_RATE*) */
    uint8_t  bw;              /* полоса из PHY-статуса: 0 = 20 МГц, 1 = 40, 2 = 80 */
    uint8_t  is_c2h;          /* 1: ответ прошивки (C2H), а не кадр эфира */
    uint8_t  crc_err, icv_err;
    uint8_t  decrypted;       /* аппаратная расшифровка выполнена */
    uint8_t  has_signal;      /* signal_dbm заполнен (есть PHY-статус) */
    int8_t   signal_dbm;      /* уровень сигнала, дБм (не ниже -120 для OFDM) */
    uint8_t  cam_id, ppdu_cnt;
    uint32_t tsf_low;
} hal_wifi_rx_frame_t;

typedef void (*hal_wifi_rx_handler_t)(const hal_wifi_rx_frame_t *frame, void *ctx);

typedef struct {
    uint32_t polls, elements, frames, c2h, crc_err, icv_err;
    uint32_t invalid;         /* дескриптор не прошёл проверку, элемент пропущен */
    uint32_t oversized;       /* кадр не помещается в буфер, пропущен */
    uint32_t tag_errors;      /* тег приёма не совпал с ожидаемым */
    uint32_t bad_hw_index;    /* аппаратный индекс вне кольца (карта не отвечает) */
    uint32_t phy_unknown_page;
    uint32_t rp, hw_idx;      /* позиции кольца: программная и аппаратная */
    uint16_t tag;             /* ожидаемый следующий тег */
    int      ready;
} hal_wifi_rx_stats_t;

/* Обрабатывает до limit готовых элементов кольца и возвращает их карте. Возвращает число
 * обработанных элементов, -1 если приём не готов (wifistart не завершён), -2 если карта
 * не отвечает. Не блокируется и не выделяет память. */
int hal_wifi_rx_poll(hal_wifi_rx_handler_t handler, void *ctx, unsigned limit);
void hal_wifi_rx_stats(hal_wifi_rx_stats_t *out);


/* ---- Выбор канала (20 МГц) ---- */
typedef struct {
    uint8_t  channel, band5;   /* выбранный канал; 1 — диапазон 5 ГГц */
    uint32_t rf18;             /* регистр 0x18 радио, прочитанный обратно: младшие 8 бит = канал */
    uint32_t rxpsel, rfectl, clktrk;
    uint8_t  cck_check;
} hal_wifi_channel_t;

/* 0 — готово, -1 wifistart не завершён, -2 недопустимый канал, -3 карта не отвечает. */
int hal_wifi_set_channel(unsigned channel, hal_wifi_channel_t *out);
unsigned hal_wifi_current_channel(void);   /* 0 — канал не выбран */

#endif
