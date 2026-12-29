/* arch/x86_64/rtw8821c_rx_defs.inc — константы приёма (RX) RTL8821C.
 *
 * ПОЛУЧЕНО АВТОМАТИЧЕСКИ скриптом tools/gen_rtw8821c_rx_defs.py из rx.h, pci.h,
 * main.h, rtw8821c.h и rtw8821c.c Linux-драйвера rtw88 (ничего не правилось вручную).
 *
 * SPDX-License-Identifier: GPL-2.0 OR BSD-3-Clause
 * Copyright(c) 2018-2019  Realtek Corporation
 */
#ifndef BIT
#define BIT(n) (1u << (n))
#endif
#ifndef GENMASK
#define GENMASK(h, l) ((0xFFFFFFFFu << (l)) & (0xFFFFFFFFu >> (31 - (h))))
#endif

#define RTW_RX_DESC_W0_PKT_LEN GENMASK(13, 0)
#define RTW_RX_DESC_W0_CRC32 BIT(14)
#define RTW_RX_DESC_W0_ICV_ERR BIT(15)
#define RTW_RX_DESC_W0_DRV_INFO_SIZE GENMASK(19, 16)
#define RTW_RX_DESC_W0_ENC_TYPE GENMASK(22, 20)
#define RTW_RX_DESC_W0_SHIFT GENMASK(25, 24)
#define RTW_RX_DESC_W0_PHYST BIT(26)
#define RTW_RX_DESC_W0_SWDEC BIT(27)
#define RTW_RX_DESC_W0_EOR BIT(30)
#define RTW_RX_DESC_W0_OWN BIT(31)
#define RTW_RX_DESC_W1_MACID GENMASK(6, 0)
#define RTW_RX_DESC_W2_C2H BIT(28)
#define RTW_RX_DESC_W2_PPDU_CNT GENMASK(30, 29)
#define RTW_RX_DESC_W3_RX_RATE GENMASK(6, 0)
#define RTW_RX_DESC_W4_BW GENMASK(5, 4)
#define RTW_RX_DESC_W5_TSFL GENMASK(31, 0)
#define RTW_RX_DESC_W6_BUF_ADDR GENMASK(31, 0)
#define RTW_RX_DESC_ENC_NONE 0
#define RTW_TRX_BD_IDX_MASK GENMASK(11, 0)
#define RTW_TRX_BD_HW_IDX_MASK GENMASK(27, 16)
#define RTW_RX_TAG_MAX 8192
#define RTW_PCI_RXBD_IDX_MPDUQ 0x3B4
#define RTW_PCI_RX_BUF_SIZE (11454 + 24)
#define RTW8821C_RX_PKT_DESC_SZ 24
#define RTW8821C_RX_BUF_DESC_SZ 8
#define RTW_DESC_RATE11M 3
#define RTW_DESC_RATEMCS0 12
#define RTW_DESC_RATE_MAX 84
#define RTW8821C_PHY_P0_VGA_W 3
#define RTW8821C_PHY_P0_VGA_MASK GENMASK(12, 8)
#define RTW8821C_PHY_P0_LNA_L_W 3
#define RTW8821C_PHY_P0_LNA_L_MASK GENMASK(15, 13)
#define RTW8821C_PHY_P0_LNA_H_W 3
#define RTW8821C_PHY_P0_LNA_H_MASK BIT(23)
#define RTW8821C_PHY_P1_PWDB_A_W 0
#define RTW8821C_PHY_P1_PWDB_A_MASK GENMASK(15, 8)
#define RTW8821C_PHY_P1_RF_MODE_W 3
#define RTW8821C_PHY_P1_RF_MODE_MASK GENMASK(29, 28)
#define RTW8821C_PHY_P1_L_RXSC_W 1
#define RTW8821C_PHY_P1_L_RXSC_MASK GENMASK(11, 8)
#define RTW8821C_PHY_P1_HT_RXSC_W 1
#define RTW8821C_PHY_P1_HT_RXSC_MASK GENMASK(15, 12)
#define RTW8821C_BIT_LNA_H_MASK BIT(3)
#define RTW8821C_BIT_LNA_L_MASK GENMASK(2, 0)
static const int8_t rtw8821c_lna_gain_table_0[8] = { 22, 8, -6, -22, -31, -40, -46, -52 };
static const int8_t rtw8821c_lna_gain_table_1[16] = { 10, 6, 2, -2, -6, -10, -14, -17, -20, -24, -28, -31, -34, -37, -40, -44 };
