/* arch/x86_64/rtw8821c_chan_defs.inc — константы выбора канала RTL8821C.
 *
 * ПОЛУЧЕНО АВТОМАТИЧЕСКИ скриптом tools/gen_rtw8821c_chan_defs.py из заголовков
 * Linux-драйвера rtw88 (ничего не правилось вручную). Каждое определение под
 * #ifndef: одноимённые константы в драйвере уже сверены с rtw88.
 *
 * SPDX-License-Identifier: GPL-2.0 OR BSD-3-Clause
 * Copyright(c) 2018-2019  Realtek Corporation
 */
#ifndef BIT
#define BIT(n) (1u << (n))
#endif

#ifndef BIT_CHECK_CCK_EN
#define BIT_CHECK_CCK_EN BIT(7)
#endif

#ifndef BIT_FEN_EN
#define BIT_FEN_EN BIT(26)
#endif

#ifndef BIT_MAC_CLK_SEL
#define BIT_MAC_CLK_SEL (BIT(20) | BIT(21))
#endif

#ifndef BIT_RFMOD
#define BIT_RFMOD (BIT(7) | BIT(8))
#endif

#ifndef BIT_RFMOD_40M
#define BIT_RFMOD_40M BIT(7)
#endif

#ifndef BIT_RFMOD_80M
#define BIT_RFMOD_80M BIT(8)
#endif

#ifndef BIT_SHIFT_MAC_CLK_SEL
#define BIT_SHIFT_MAC_CLK_SEL 20
#endif

#ifndef BIT_MASK_TXSC_20M
#define BIT_MASK_TXSC_20M 0xf
#endif

#ifndef BIT_SHIFT_TXSC_20M
#define BIT_SHIFT_TXSC_20M 0
#endif

#ifndef BIT_TXSC_20M
#define BIT_TXSC_20M(x) (((x) & BIT_MASK_TXSC_20M) << BIT_SHIFT_TXSC_20M)
#endif

#ifndef BIT_MASK_TXSC_40M
#define BIT_MASK_TXSC_40M 0xf
#endif

#ifndef BIT_SHIFT_TXSC_40M
#define BIT_SHIFT_TXSC_40M 4
#endif

#ifndef BIT_TXSC_40M
#define BIT_TXSC_40M(x) (((x) & BIT_MASK_TXSC_40M) << BIT_SHIFT_TXSC_40M)
#endif

#ifndef BIT_WL_RST
#define BIT_WL_RST BIT(16)
#endif

#ifndef BTG_CCA
#define BTG_CCA 0x0e
#endif

#ifndef BTG_LNA
#define BTG_LNA 0xfc84
#endif

#ifndef B_BTG_SWITCH
#define B_BTG_SWITCH BIT(16)
#endif

#ifndef B_CTRL_SWITCH
#define B_CTRL_SWITCH BIT(18)
#endif

#ifndef B_WLA_SWITCH
#define B_WLA_SWITCH BIT(23)
#endif

#ifndef B_WLG_SWITCH
#define B_WLG_SWITCH BIT(21)
#endif

#ifndef B_WL_SWITCH
#define B_WL_SWITCH (BIT(20) | BIT(22))
#endif

#ifndef IS_CH_5G_BAND_1
#define IS_CH_5G_BAND_1(channel) ((channel) >= 36 && (channel <= 48))
#endif

#ifndef IS_CH_5G_BAND_2
#define IS_CH_5G_BAND_2(channel) ((channel) >= 52 && (channel <= 64))
#endif

#ifndef IS_CH_5G_BAND_3
#define IS_CH_5G_BAND_3(channel) ((channel) >= 100 && (channel <= 144))
#endif

#ifndef IS_CH_5G_BAND_4
#define IS_CH_5G_BAND_4(channel) ((channel) >= 149 && (channel <= 177))
#endif

#ifndef IS_CH_5G_BAND
#define IS_CH_5G_BAND(channel) (IS_CH_5G_BAND_1(channel) || IS_CH_5G_BAND_2(channel) ||  	 IS_CH_5G_BAND_3(channel) || IS_CH_5G_BAND_4(channel))
#endif

#ifndef MAC_CLK_HW_DEF_80M
#define MAC_CLK_HW_DEF_80M 0
#endif

#ifndef MAC_CLK_SPEED
#define MAC_CLK_SPEED 80
#endif

#ifndef MASKBYTE2
#define MASKBYTE2 0xff0000
#endif

#ifndef MASKDWORD
#define MASKDWORD 0xffffffff
#endif

#ifndef MASKLWORD
#define MASKLWORD 0x0000ffff
#endif

#ifndef REG_ACBB0
#define REG_ACBB0 0x948
#endif

#ifndef REG_ACBBRXFIR
#define REG_ACBBRXFIR 0x94c
#endif

#ifndef REG_ADC160
#define REG_ADC160 0x08C4
#endif

#ifndef REG_ADC40
#define REG_ADC40 0x8c8
#endif

#ifndef REG_ADCCLK
#define REG_ADCCLK 0x08AC
#endif

#ifndef REG_AFE_CTRL1
#define REG_AFE_CTRL1 0x0024
#endif

#ifndef REG_CCK_CHECK
#define REG_CCK_CHECK 0x0454
#endif

#ifndef REG_CHFIR
#define REG_CHFIR 0x8f0
#endif

#ifndef REG_CLKTRK
#define REG_CLKTRK 0x0860
#endif

#ifndef REG_DATA_SC
#define REG_DATA_SC 0x0483
#endif

#ifndef REG_DMEM_CTRL
#define REG_DMEM_CTRL 0x1080
#endif

#ifndef REG_ENRXCCA
#define REG_ENRXCCA 0xa84
#endif

#ifndef REG_ENTXCCK
#define REG_ENTXCCK 0xa80
#endif

#ifndef REG_RFECTL
#define REG_RFECTL 0xcb8
#endif

#ifndef REG_RXCCAMSK
#define REG_RXCCAMSK 0x814
#endif

#ifndef REG_RXPSEL
#define REG_RXPSEL 0x0808
#endif

#ifndef REG_RXSB
#define REG_RXSB 0x0a00
#endif

#ifndef REG_SYS_CTRL
#define REG_SYS_CTRL 0x000
#endif

#ifndef REG_TXDFIR
#define REG_TXDFIR 0xc20
#endif

#ifndef REG_TXFILTER
#define REG_TXFILTER 0xaac
#endif

#ifndef REG_TXSCALE_A
#define REG_TXSCALE_A 0x0c1c
#endif

#ifndef REG_TXSF2
#define REG_TXSF2 0xa24
#endif

#ifndef REG_TXSF6
#define REG_TXSF6 0xa28
#endif

#ifndef REG_USTIME_EDCA
#define REG_USTIME_EDCA 0x0638
#endif

#ifndef REG_USTIME_TSF
#define REG_USTIME_TSF 0x055C
#endif

#ifndef REG_WMAC_TRXPTCL_CTL
#define REG_WMAC_TRXPTCL_CTL 0x0668
#endif

#ifndef RF18_BAND_2G
#define RF18_BAND_2G (0)
#endif

#ifndef RF18_BAND_5G
#define RF18_BAND_5G (BIT(16) | BIT(8))
#endif

#ifndef RF18_BAND_MASK
#define RF18_BAND_MASK (BIT(16) | BIT(9) | BIT(8))
#endif

#ifndef RF18_BW_20M
#define RF18_BW_20M (BIT(11) | BIT(10))
#endif

#ifndef RF18_BW_40M
#define RF18_BW_40M (BIT(11))
#endif

#ifndef RF18_BW_80M
#define RF18_BW_80M (BIT(10))
#endif

#ifndef RF18_BW_MASK
#define RF18_BW_MASK (BIT(11) | BIT(10))
#endif

#ifndef MASKBYTE0
#define MASKBYTE0 0xff
#endif

#ifndef RF18_CHANNEL_MASK
#define RF18_CHANNEL_MASK (MASKBYTE0)
#endif

#ifndef RF18_RFSI_GE
#define RF18_RFSI_GE (BIT(17))
#endif

#ifndef RF18_RFSI_GT
#define RF18_RFSI_GT (BIT(18))
#endif

#ifndef RF18_RFSI_MASK
#define RF18_RFSI_MASK (BIT(18) | BIT(17))
#endif

#ifndef RFREG_MASK
#define RFREG_MASK 0xfffff
#endif

#ifndef RF_LUTDBG
#define RF_LUTDBG 0xdf
#endif

#ifndef RF_LUTWA
#define RF_LUTWA 0x33
#endif

#ifndef RF_LUTWD0
#define RF_LUTWD0 0x3f
#endif

#ifndef RF_LUTWE2
#define RF_LUTWE2 0xee
#endif

#ifndef RF_XTALX2
#define RF_XTALX2 0xb8
#endif

#ifndef WLG_CCA
#define WLG_CCA 0x12
#endif

#ifndef WLG_LNA
#define WLG_LNA 0x7532
#endif

#define RTW8821C_RF_BASE_A 0x2800
static const uint16_t rtw8821c_swing2setting[4] = { 0x200, 0x16a, 0x101, 0x0b6 };
/* RFE-опции с антенным путём BTG (hal->rfe_btg) */
#define RTW8821C_RFE_IS_BTG(o) ((o) == 0x2 || (o) == 0x4 || (o) == 0x7 || (o) == 0xa || (o) == 0xc || (o) == 0xf)
