/* tools/rtw8821c_hw_vectors.inc — ПОЛУЧЕНО скриптом tools/gen_rtw8821c_hw_vectors.py
 * из rtw8821c.c и pci.h Linux-драйвера rtw88. Не править вручную. */

/* Включение питания (PCIe, ревизия D): записи в порядке выполнения. */
static const struct { uint16_t off; uint8_t val; } pwr_on_writes[] = {
    { 0x0005, 0x00 },
    { 0x0300, 0x00 },
    { 0x0301, 0x00 },
    { 0x0005, 0x00 },
    { 0x0075, 0x01 },
    { 0x0075, 0x00 },
    { 0x0006, 0x03 },
    { 0x0005, 0x00 },
    { 0x0005, 0x00 },
    { 0x0005, 0x01 },
    { 0x0020, 0x08 },
    { 0x0074, 0x20 },
    { 0x0022, 0x00 },
    { 0x0062, 0xE0 },
    { 0x0061, 0x00 },
    { 0x007C, 0x00 },
};

/* Ожидания: перед какой по счёту записью стоит опрос (offset, mask, value). */
static const struct { unsigned after_writes; uint16_t off; uint8_t mask, val; } pwr_on_polls[] = {
    { 5, 0x0006, 0x02, 0x02 },
    { 10, 0x0005, 0x01, 0x00 },
};

#define V_RTK_PCI_CTRL 0x300u
#define V_RTK_PCI_TXBD_DESA_BCNQ 0x308u
#define V_RTK_PCI_TXBD_DESA_H2CQ 0x1320u
#define V_RTK_PCI_TXBD_DESA_MGMTQ 0x310u
#define V_RTK_PCI_TXBD_DESA_BKQ 0x330u
#define V_RTK_PCI_TXBD_DESA_BEQ 0x328u
#define V_RTK_PCI_TXBD_DESA_VIQ 0x320u
#define V_RTK_PCI_TXBD_DESA_VOQ 0x318u
#define V_RTK_PCI_TXBD_DESA_HI0Q 0x340u
#define V_RTK_PCI_RXBD_DESA_MPDUQ 0x338u
#define V_RTK_PCI_TXBD_NUM_H2CQ 0x1328u
#define V_RTK_PCI_TXBD_NUM_MGMTQ 0x380u
#define V_RTK_PCI_TXBD_NUM_BKQ 0x38Au
#define V_RTK_PCI_TXBD_NUM_BEQ 0x388u
#define V_RTK_PCI_TXBD_NUM_VIQ 0x386u
#define V_RTK_PCI_TXBD_NUM_VOQ 0x384u
#define V_RTK_PCI_TXBD_NUM_HI0Q 0x38Cu
#define V_RTK_PCI_RXBD_NUM_MPDUQ 0x382u
#define V_RTK_PCI_TXBD_RWPTR_CLR 0x39Cu
#define V_RTK_PCI_TXBD_H2CQ_CSR 0x1330u
#define V_RTK_PCI_HIMR0 0xB0u
#define V_RTK_PCI_HISR0 0xB4u
#define V_RTK_PCI_HIMR1 0xB8u
#define V_RTK_PCI_HISR1 0xBCu
#define V_RTK_PCI_HIMR3 0x10B8u
#define V_RTK_PCI_HISR3 0x10BCu
#define V_BIT_RST_TRXDMA_INTF 0x100000u
#define V_BIT_RX_TAG_EN 0x8000u
#define V_BIT_CLR_H2CQ_HOST_IDX 0x10000u
#define V_BIT_CLR_H2CQ_HW_IDX 0x100u

/* rtw_mac_init(): ожидаемые записи (ширина в битах, смещение, значение) по порядку. */
static const struct { unsigned w; uint32_t a, v; } mac_init_writes[] = {
    { 16, 0x010C, 0xC5A0 },
    { 8, 0x0100, 0x0 },
    { 8, 0x0100, 0xFF },
    { 32, 0x1330, 0x80000000 },
    { 16, 0x0230, 0x10 },
    { 16, 0x0234, 0x10 },
    { 16, 0x0238, 0x10 },
    { 16, 0x023C, 0xE },
    { 16, 0x0240, 0x18D },
    { 32, 0x022C, 0x80000000 },
    { 16, 0x0204, 0x1CC },
    { 8, 0x0422, 0x10 },
    { 16, 0x0424, 0x1CC },
    { 16, 0x0206, 0x1CC },
    { 16, 0x0456, 0x1CC },
    { 32, 0x011C, 0x3EFF },
    { 8, 0x0208, 0x1 },
    { 8, 0x0103, 0x0 },
    { 32, 0x0244, 0xFA00 },
    { 32, 0x024C, 0xFA00 },
    { 32, 0x0248, 0xFE00 },
    { 8, 0x0254, 0x1 },
    { 8, 0x0254, 0x5 },
    { 8, 0x020D, 0x80 },
    { 8, 0x0455, 0x70 },
    { 8, 0x045E, 0x4 },
    { 8, 0x04E5, 0xE4 },
    { 8, 0x04E6, 0x9 },
    { 32, 0x04C8, 0x202008FF },
    { 16, 0x04CE, 0x801 },
    { 8, 0x1448, 0x6 },
    { 8, 0x144A, 0x6 },
    { 8, 0x144C, 0x6 },
    { 8, 0x144E, 0x6 },
    { 8, 0x0480, 0x20 },
    { 8, 0x05B4, 0x0 },
    { 16, 0x0522, 0x0 },
    { 8, 0x051B, 0x9 },
    { 8, 0x0512, 0x19 },
    { 32, 0x0514, 0x10100E0A },
    { 16, 0x0502, 0x186 },
    { 16, 0x0506, 0x3BC },
    { 32, 0x0544, 0x1B0005 },
    { 16, 0x055E, 0x3030 },
    { 8, 0x0550, 0x8 },
    { 32, 0x0540, 0x6404 },
    { 8, 0x0558, 0x4 },
    { 8, 0x0559, 0x2 },
    { 8, 0x0521, 0x0 },
    { 16, 0x06A0, 0xFFFF },
    { 16, 0x06A2, 0xFFF },
    { 16, 0x06A4, 0xFFFF },
    { 32, 0x0608, 0xE400220E },
    { 8, 0x060C, 0x18 },
    { 8, 0x0606, 0x30 },
    { 8, 0x0605, 0x30 },
    { 8, 0x0639, 0x40 },
    { 8, 0x066C, 0x2 },
    { 8, 0x0718, 0x40 },
    { 32, 0x07D8, 0xB0810041 },
    { 8, 0x07D4, 0x98 },
    { 8, 0x060F, 0x4 },
    { 8, 0x0115, 0xF },
    { 32, 0x0608, 0xF400220E },
    { 32, 0x07D4, 0x98 },
};
#define V_MAC_EV_AFTER_TXDMA 4
#define V_MAC_EV_AFTER_LLT 17
#define V_MAC_EV_AFTER_H2C 24
#define V_MAC_EV_AFTER_CHIP 61
#define V_MAC_RSVD_BOUNDARY 460
#define V_MAC_PUBQ_PAGES 397
#define V_MAC_H2CQ_PAGE 500
#define V_REG_AUTO_LLT_V1 0x208u
#define V_REG_H2C_PKT_WRITEADDR 0x10D4u
#define V_REG_H2C_PKT_READADDR 0x10D0u
#define V_REG_CR 0x100u
#define V_REG_RCR 0x608u
#define V_REG_TXDMA_PQ_MAP 0x10Cu
#define V_MAC_CR_FINAL 0xFFu
#define V_MAC_PQMAP_FINAL 0xC5A0u
#define V_MAC_RCR_FINAL 0xF400220Eu

/* ---- приём: поля RX-дескриптора (слово определяется именем Wn) ---- */
#define V_RXD_W0_PKT_LEN_LO 0
#define V_RXD_W0_PKT_LEN_HI 13
#define V_RXD_W0_CRC32_LO 14
#define V_RXD_W0_CRC32_HI 14
#define V_RXD_W0_ICV_ERR_LO 15
#define V_RXD_W0_ICV_ERR_HI 15
#define V_RXD_W0_DRV_INFO_SIZE_LO 16
#define V_RXD_W0_DRV_INFO_SIZE_HI 19
#define V_RXD_W0_ENC_TYPE_LO 20
#define V_RXD_W0_ENC_TYPE_HI 22
#define V_RXD_W0_SHIFT_LO 24
#define V_RXD_W0_SHIFT_HI 25
#define V_RXD_W0_PHYST_LO 26
#define V_RXD_W0_PHYST_HI 26
#define V_RXD_W0_SWDEC_LO 27
#define V_RXD_W0_SWDEC_HI 27
#define V_RXD_W0_EOR_LO 30
#define V_RXD_W0_EOR_HI 30
#define V_RXD_W0_OWN_LO 31
#define V_RXD_W0_OWN_HI 31
#define V_RXD_W1_MACID_LO 0
#define V_RXD_W1_MACID_HI 6
#define V_RXD_W2_C2H_LO 28
#define V_RXD_W2_C2H_HI 28
#define V_RXD_W2_PPDU_CNT_LO 29
#define V_RXD_W2_PPDU_CNT_HI 30
#define V_RXD_W3_RX_RATE_LO 0
#define V_RXD_W3_RX_RATE_HI 6
#define V_RXD_W4_BW_LO 4
#define V_RXD_W4_BW_HI 5
#define V_RXD_W5_TSFL_LO 0
#define V_RXD_W5_TSFL_HI 31
#define V_RXD_W6_BUF_ADDR_LO 0
#define V_RXD_W6_BUF_ADDR_HI 31
#define V_PHY_P0_VGA_W 3
#define V_PHY_P0_VGA_LO 8
#define V_PHY_P0_VGA_HI 12
#define V_PHY_P0_LNA_L_W 3
#define V_PHY_P0_LNA_L_LO 13
#define V_PHY_P0_LNA_L_HI 15
#define V_PHY_P0_LNA_H_W 3
#define V_PHY_P0_LNA_H_LO 23
#define V_PHY_P0_LNA_H_HI 23
#define V_PHY_P1_PWDB_A_W 0
#define V_PHY_P1_PWDB_A_LO 8
#define V_PHY_P1_PWDB_A_HI 15
#define V_PHY_P1_RF_MODE_W 3
#define V_PHY_P1_RF_MODE_LO 28
#define V_PHY_P1_RF_MODE_HI 29
#define V_PHY_P1_L_RXSC_W 1
#define V_PHY_P1_L_RXSC_LO 8
#define V_PHY_P1_L_RXSC_HI 11
#define V_PHY_P1_HT_RXSC_W 1
#define V_PHY_P1_HT_RXSC_LO 12
#define V_PHY_P1_HT_RXSC_HI 15
#define V_RX_HW_IDX_LO 16
#define V_RX_HW_IDX_HI 27
#define V_RTK_PCI_RXBD_IDX_MPDUQ 0x3B4u
#define V_RX_TAG_MAX 8192
#define V_RX_BUF_SIZE 11478
#define V_RX_PKT_DESC_SZ 24
#define V_PHY_STATUS_SIZE 4
#define V_DESC_RATE1M 0
#define V_DESC_RATE6M 4
#define V_DESC_RATE11M 3
#define V_DESC_RATEMCS0 12
#define V_DESC_RATE_MAX 84
static const int V_lna_gain_0[8] = { 22, 8, -6, -22, -31, -40, -46, -52 };
static const int V_lna_gain_1[16] = { 10, 6, 2, -2, -6, -10, -14, -17, -20, -24, -28, -31, -34, -37, -40, -44 };

/* выбор канала: канал, RFE, swing, число событий, хэш последовательности, RF18 после */
static const struct { unsigned ch, rfe, sw2g, sw5g, events; uint32_t hash, rf18; } chan_vectors[] = {
    { 1, 0x02, 0, 0, 37, 0x39F897D6u, 0x8FC01u },
    { 6, 0x02, 3, 0, 37, 0xE1140C2Au, 0x8FC06u },
    { 11, 0x00, 9, 0, 37, 0x2C3C3F0Eu, 0x8FC0Bu },
    { 13, 0x00, 12, 0, 37, 0x40983D9Eu, 0x8FC0Du },
    { 14, 0x02, 6, 0, 37, 0x444AD605u, 0x8FC0Eu },
    { 36, 0x02, 0, 3, 30, 0xFFE20B7Fu, 0x9FD24u },
    { 48, 0x00, 0, 9, 30, 0x4D1FD4DAu, 0x9FD30u },
    { 52, 0x00, 0, 6, 30, 0x22DF9835u, 0x9FD34u },
    { 64, 0x04, 0, 0, 30, 0x6862CB79u, 0x9FD40u },
    { 100, 0x04, 0, 1, 30, 0x3DDC3855u, 0xBFD64u },
    { 116, 0x07, 0, 3, 30, 0x1DAE16AAu, 0xBFD74u },
    { 140, 0x02, 0, 0, 30, 0x1E2EED0Du, 0xBFD8Cu },
    { 144, 0x02, 0, 10, 30, 0xAF1EB53Bu, 0xDFD90u },
    { 149, 0x0F, 0, 5, 30, 0x120848E5u, 0xDFD95u },
    { 165, 0x00, 0, 0, 30, 0x197B99D2u, 0xDFDA5u },
    { 177, 0x0C, 0, 8, 30, 0x74CA740Eu, 0xDFDB1u },
};
#define V_CH_PARAM0 0x11223344u
#define V_CH_PARAM1 0x55667788u
#define V_CH_PARAM2 0x99AABBCCu
#define V_RF_BASE_A 0x2800u
static const struct { unsigned addr; uint32_t val; } rf_init[] = {
    { 0x18, 0xFFFFFu },
    { 0xDF, 0xA5A5Au },
    { 0x64, 0x12345u },
    { 0xB8, 0x5C321u },
};
