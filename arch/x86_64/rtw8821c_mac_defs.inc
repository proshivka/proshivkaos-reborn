/* arch/x86_64/rtw8821c_mac_defs.inc — константы для rtw_mac_init() RTL8821C.
 *
 * ПОЛУЧЕНО АВТОМАТИЧЕСКИ скриптом tools/gen_rtw8821c_mac_defs.py из заголовков
 * Linux-драйвера rtw88 (ничего не правилось вручную). Каждое определение под
 * #ifndef: одноимённые константы в драйвере уже сверены с rtw88.
 *
 * SPDX-License-Identifier: GPL-2.0 OR BSD-3-Clause
 * Copyright(c) 2018-2019  Realtek Corporation
 */
#ifndef BIT
#define BIT(n) (1u << (n))
#endif

#ifndef BIT_APP_PHYSTS
#define BIT_APP_PHYSTS BIT(28)
#endif

#ifndef BIT_AUTO_INIT_LLT_V1
#define BIT_AUTO_INIT_LLT_V1 BIT(0)
#endif

#ifndef BIT_DIS_CHK_VHTSIGB_CRC
#define BIT_DIS_CHK_VHTSIGB_CRC BIT(6)
#endif

#ifndef BIT_EN_BCN_FUNCTION
#define BIT_EN_BCN_FUNCTION BIT(3)
#endif

#ifndef BIT_EN_EOF_V1
#define BIT_EN_EOF_V1 BIT(2)
#endif

#ifndef BIT_EN_PRECNT
#define BIT_EN_PRECNT BIT(11)
#endif

#ifndef BIT_EN_WR_FREE_TAIL
#define BIT_EN_WR_FREE_TAIL BIT(20)
#endif

#ifndef BIT_H2CQ_FULL
#define BIT_H2CQ_FULL BIT(31)
#endif

#ifndef BIT_LD_RQPN
#define BIT_LD_RQPN BIT(31)
#endif

#ifndef BIT_MASK_BLK_DESC_NUM
#define BIT_MASK_BLK_DESC_NUM GENMASK(7, 4)
#endif

#ifndef BIT_RXDMA_ARBBW_EN
#define BIT_RXDMA_ARBBW_EN BIT(0)
#endif

#ifndef BIT_SIFS_BK_EN
#define BIT_SIFS_BK_EN BIT(12)
#endif

#ifndef BIT_TSFT_SEL_TIMER0
#define BIT_TSFT_SEL_TIMER0 (BIT(4) | BIT(5) | BIT(6))
#endif

#ifndef BIT_MASK_TXDMA_BEQ_MAP
#define BIT_MASK_TXDMA_BEQ_MAP 0x3
#endif

#ifndef BIT_SHIFT_TXDMA_BEQ_MAP
#define BIT_SHIFT_TXDMA_BEQ_MAP 8
#endif

#ifndef BIT_TXDMA_BEQ_MAP
#define BIT_TXDMA_BEQ_MAP(x) (((x) & BIT_MASK_TXDMA_BEQ_MAP) << BIT_SHIFT_TXDMA_BEQ_MAP)
#endif

#ifndef BIT_MASK_TXDMA_BKQ_MAP
#define BIT_MASK_TXDMA_BKQ_MAP 0x3
#endif

#ifndef BIT_SHIFT_TXDMA_BKQ_MAP
#define BIT_SHIFT_TXDMA_BKQ_MAP 10
#endif

#ifndef BIT_TXDMA_BKQ_MAP
#define BIT_TXDMA_BKQ_MAP(x) (((x) & BIT_MASK_TXDMA_BKQ_MAP) << BIT_SHIFT_TXDMA_BKQ_MAP)
#endif

#ifndef BIT_MASK_TXDMA_HIQ_MAP
#define BIT_MASK_TXDMA_HIQ_MAP 0x3
#endif

#ifndef BIT_SHIFT_TXDMA_HIQ_MAP
#define BIT_SHIFT_TXDMA_HIQ_MAP 14
#endif

#ifndef BIT_TXDMA_HIQ_MAP
#define BIT_TXDMA_HIQ_MAP(x) (((x) & BIT_MASK_TXDMA_HIQ_MAP) << BIT_SHIFT_TXDMA_HIQ_MAP)
#endif

#ifndef BIT_MASK_TXDMA_MGQ_MAP
#define BIT_MASK_TXDMA_MGQ_MAP 0x3
#endif

#ifndef BIT_SHIFT_TXDMA_MGQ_MAP
#define BIT_SHIFT_TXDMA_MGQ_MAP 12
#endif

#ifndef BIT_TXDMA_MGQ_MAP
#define BIT_TXDMA_MGQ_MAP(x) (((x) & BIT_MASK_TXDMA_MGQ_MAP) << BIT_SHIFT_TXDMA_MGQ_MAP)
#endif

#ifndef BIT_MASK_TXDMA_VIQ_MAP
#define BIT_MASK_TXDMA_VIQ_MAP 0x3
#endif

#ifndef BIT_SHIFT_TXDMA_VIQ_MAP
#define BIT_SHIFT_TXDMA_VIQ_MAP 6
#endif

#ifndef BIT_TXDMA_VIQ_MAP
#define BIT_TXDMA_VIQ_MAP(x) (((x) & BIT_MASK_TXDMA_VIQ_MAP) << BIT_SHIFT_TXDMA_VIQ_MAP)
#endif

#ifndef BIT_MASK_TXDMA_VOQ_MAP
#define BIT_MASK_TXDMA_VOQ_MAP 0x3
#endif

#ifndef BIT_SHIFT_TXDMA_VOQ_MAP
#define BIT_SHIFT_TXDMA_VOQ_MAP 4
#endif

#ifndef BIT_TXDMA_VOQ_MAP
#define BIT_TXDMA_VOQ_MAP(x) (((x) & BIT_MASK_TXDMA_VOQ_MAP) << BIT_SHIFT_TXDMA_VOQ_MAP)
#endif

#ifndef C2H_PKT_BUF
#define C2H_PKT_BUF 256
#endif

#ifndef FAST_EDCA_BE_TH
#define FAST_EDCA_BE_TH 0x06
#endif

#ifndef FAST_EDCA_BK_TH
#define FAST_EDCA_BK_TH 0x06
#endif

#ifndef FAST_EDCA_VI_TH
#define FAST_EDCA_VI_TH 0x06
#endif

#ifndef FAST_EDCA_VO_TH
#define FAST_EDCA_VO_TH 0x06
#endif

#ifndef BIT_HCI_TXDMA_EN
#define BIT_HCI_TXDMA_EN BIT(0)
#endif

#ifndef BIT_HCI_RXDMA_EN
#define BIT_HCI_RXDMA_EN BIT(1)
#endif

#ifndef BIT_TXDMA_EN
#define BIT_TXDMA_EN BIT(2)
#endif

#ifndef BIT_RXDMA_EN
#define BIT_RXDMA_EN BIT(3)
#endif

#ifndef BIT_PROTOCOL_EN
#define BIT_PROTOCOL_EN BIT(4)
#endif

#ifndef BIT_SCHEDULE_EN
#define BIT_SCHEDULE_EN BIT(5)
#endif

#ifndef BIT_MACTXEN
#define BIT_MACTXEN BIT(6)
#endif

#ifndef BIT_MACRXEN
#define BIT_MACRXEN BIT(7)
#endif

#ifndef MAC_TRX_ENABLE
#define MAC_TRX_ENABLE (BIT_HCI_TXDMA_EN | BIT_HCI_RXDMA_EN | BIT_TXDMA_EN |  			BIT_RXDMA_EN | BIT_PROTOCOL_EN | BIT_SCHEDULE_EN |  			BIT_MACTXEN | BIT_MACRXEN)
#endif

#ifndef PHY_STATUS_SIZE
#define PHY_STATUS_SIZE 4
#endif

#ifndef REG_ACKTO_CCK
#define REG_ACKTO_CCK 0x0639
#endif

#ifndef REG_AMPDU_MAX_TIME_V1
#define REG_AMPDU_MAX_TIME_V1 0x0455
#endif

#ifndef REG_AUTO_LLT_V1
#define REG_AUTO_LLT_V1 0x0208
#endif

#ifndef REG_BAR_MODE_CTRL
#define REG_BAR_MODE_CTRL 0x04CC
#endif

#ifndef REG_BCNDMATIM
#define REG_BCNDMATIM 0x0559
#endif

#ifndef REG_BCNQ1_BDNY_V1
#define REG_BCNQ1_BDNY_V1 0x0456
#endif

#ifndef REG_BCNQ_BDNY_V1
#define REG_BCNQ_BDNY_V1 0x0424
#endif

#ifndef REG_BCN_CTRL
#define REG_BCN_CTRL 0x0550
#endif

#ifndef REG_CR
#define REG_CR 0x0100
#endif

#ifndef REG_DRVERLYINT
#define REG_DRVERLYINT 0x0558
#endif

#ifndef REG_EDCA_VI_PARAM
#define REG_EDCA_VI_PARAM 0x0504
#endif

#ifndef REG_EDCA_VO_PARAM
#define REG_EDCA_VO_PARAM 0x0500
#endif

#ifndef REG_FAST_EDCA_BEBK_SETTING
#define REG_FAST_EDCA_BEBK_SETTING 0x144C
#endif

#ifndef REG_FAST_EDCA_VOVI_SETTING
#define REG_FAST_EDCA_VOVI_SETTING 0x1448
#endif

#ifndef REG_FIFOPAGE_CTRL_2
#define REG_FIFOPAGE_CTRL_2 0x0204
#endif

#ifndef REG_FIFOPAGE_INFO_1
#define REG_FIFOPAGE_INFO_1 0x0230
#endif

#ifndef REG_FIFOPAGE_INFO_2
#define REG_FIFOPAGE_INFO_2 0x0234
#endif

#ifndef REG_FIFOPAGE_INFO_3
#define REG_FIFOPAGE_INFO_3 0x0238
#endif

#ifndef REG_FIFOPAGE_INFO_4
#define REG_FIFOPAGE_INFO_4 0x023C
#endif

#ifndef REG_FIFOPAGE_INFO_5
#define REG_FIFOPAGE_INFO_5 0x0240
#endif

#ifndef REG_FWHW_TXQ_CTRL
#define REG_FWHW_TXQ_CTRL 0x0420
#endif

#ifndef REG_H2CQ_CSR
#define REG_H2CQ_CSR 0x1330
#endif

#ifndef REG_H2C_HEAD
#define REG_H2C_HEAD 0x0244
#endif

#ifndef REG_H2C_INFO
#define REG_H2C_INFO 0x0254
#endif

#ifndef REG_H2C_PKT_READADDR
#define REG_H2C_PKT_READADDR 0x10D0
#endif

#ifndef REG_H2C_PKT_WRITEADDR
#define REG_H2C_PKT_WRITEADDR 0x10D4
#endif

#ifndef REG_H2C_READ_ADDR
#define REG_H2C_READ_ADDR 0x024C
#endif

#ifndef REG_H2C_TAIL
#define REG_H2C_TAIL 0x0248
#endif

#ifndef REG_INIRTS_RATE_SEL
#define REG_INIRTS_RATE_SEL 0x0480
#endif

#ifndef REG_PIFS
#define REG_PIFS 0x0512
#endif

#ifndef REG_PRECNT_CTRL
#define REG_PRECNT_CTRL 0x04E5
#endif

#ifndef REG_PROT_MODE_CTRL
#define REG_PROT_MODE_CTRL 0x04C8
#endif

#ifndef REG_RCR
#define REG_RCR 0x0608
#endif

#ifndef REG_RD_NAV_NXT
#define REG_RD_NAV_NXT 0x0544
#endif

#ifndef REG_RQPN_CTRL_2
#define REG_RQPN_CTRL_2 0x022C
#endif

#ifndef REG_RXFF_BNDY
#define REG_RXFF_BNDY 0x011C
#endif

#ifndef REG_RXFLTMAP0
#define REG_RXFLTMAP0 0x06A0
#endif

#ifndef REG_RXFLTMAP1
#define REG_RXFLTMAP1 0x06A2
#endif

#ifndef REG_RXFLTMAP2
#define REG_RXFLTMAP2 0x06A4
#endif

#ifndef REG_RXTSF_OFFSET_CCK
#define REG_RXTSF_OFFSET_CCK 0x055E
#endif

#ifndef REG_RX_DRVINFO_SZ
#define REG_RX_DRVINFO_SZ 0x060F
#endif

#ifndef REG_RX_PKT_LIMIT
#define REG_RX_PKT_LIMIT 0x060C
#endif

#ifndef SDIO_LOCAL_OFFSET
#define SDIO_LOCAL_OFFSET 0x10250000
#endif

#ifndef REG_SDIO_FREE_TXPG
#define REG_SDIO_FREE_TXPG (SDIO_LOCAL_OFFSET + 0x0020)
#endif

#ifndef REG_SDIO_TX_CTRL
#define REG_SDIO_TX_CTRL (SDIO_LOCAL_OFFSET + 0x0000)
#endif

#ifndef REG_SIFS
#define REG_SIFS 0x0514
#endif

#ifndef REG_SLOT
#define REG_SLOT 0x051B
#endif

#ifndef REG_SND_PTCL_CTRL
#define REG_SND_PTCL_CTRL 0x0718
#endif

#ifndef REG_TBTT_PROHIBIT
#define REG_TBTT_PROHIBIT 0x0540
#endif

#ifndef REG_TCR
#define REG_TCR 0x0604
#endif

#ifndef REG_TIMER0_SRC_SEL
#define REG_TIMER0_SRC_SEL 0x05B4
#endif

#ifndef REG_TRXFF_BNDY
#define REG_TRXFF_BNDY 0x0114
#endif

#ifndef REG_TXDMA_OFFSET_CHK
#define REG_TXDMA_OFFSET_CHK 0x020C
#endif

#ifndef REG_TXDMA_PQ_MAP
#define REG_TXDMA_PQ_MAP 0x010C
#endif

#ifndef REG_TXPAUSE
#define REG_TXPAUSE 0x0522
#endif

#ifndef REG_TX_HANG_CTRL
#define REG_TX_HANG_CTRL 0x045E
#endif

#ifndef REG_TX_PTCL_CTRL
#define REG_TX_PTCL_CTRL 0x0520
#endif

#ifndef REG_WMAC_OPTION_FUNCTION
#define REG_WMAC_OPTION_FUNCTION 0x07D0
#endif

#ifndef REG_WMAC_TRXPTCL_CTL_H
#define REG_WMAC_TRXPTCL_CTL_H 0x066C
#endif

#ifndef RSVD_PG_CPU_INSTRUCTION_NUM
#define RSVD_PG_CPU_INSTRUCTION_NUM 0
#endif

#ifndef RSVD_PG_FW_TXBUF_NUM
#define RSVD_PG_FW_TXBUF_NUM 4
#endif

#ifndef RSVD_PG_H2CQ_NUM
#define RSVD_PG_H2CQ_NUM 8
#endif

#ifndef RSVD_PG_H2C_EXTRAINFO_NUM
#define RSVD_PG_H2C_EXTRAINFO_NUM 24
#endif

#ifndef RSVD_PG_H2C_STATICINFO_NUM
#define RSVD_PG_H2C_STATICINFO_NUM 8
#endif

#ifndef TX_PAGE_SIZE_SHIFT
#define TX_PAGE_SIZE_SHIFT 7
#endif

#ifndef TX_PAGE_SIZE
#define TX_PAGE_SIZE (1 << TX_PAGE_SIZE_SHIFT)
#endif

#ifndef WLAN_AMPDU_MAX_TIME
#define WLAN_AMPDU_MAX_TIME 0x70
#endif

#ifndef WLAN_BAR_RETRY_LIMIT
#define WLAN_BAR_RETRY_LIMIT 0x01
#endif

#ifndef WLAN_BCN_DMA_TIME
#define WLAN_BCN_DMA_TIME 0x02
#endif

#ifndef WLAN_DRV_EARLY_INT
#define WLAN_DRV_EARLY_INT 0x04
#endif

#ifndef WLAN_MAC_OPT_FUNC2
#define WLAN_MAC_OPT_FUNC2 0xb0810041
#endif

#ifndef WLAN_MAC_OPT_NORM_FUNC1
#define WLAN_MAC_OPT_NORM_FUNC1 0x98
#endif

#ifndef WLAN_MAX_AGG_PKT_LIMIT
#define WLAN_MAX_AGG_PKT_LIMIT 0x20
#endif

#ifndef WLAN_RDG_NAV
#define WLAN_RDG_NAV 0x05
#endif

#ifndef WLAN_TXOP_NAV
#define WLAN_TXOP_NAV 0x1B
#endif

#ifndef WLAN_NAV_CFG
#define WLAN_NAV_CFG (WLAN_RDG_NAV | (WLAN_TXOP_NAV << 16))
#endif

#ifndef WLAN_PIFS_TIME
#define WLAN_PIFS_TIME 0x19
#endif

#ifndef WLAN_PRE_TXCNT_TIME_TH
#define WLAN_PRE_TXCNT_TIME_TH 0x1E4
#endif

#ifndef WLAN_RA_TRY_RATE_AGG_LIMIT
#define WLAN_RA_TRY_RATE_AGG_LIMIT 0x08
#endif

#ifndef WLAN_RCR_CFG
#define WLAN_RCR_CFG 0xE400220E
#endif

#ifndef WLAN_RTS_LEN_TH
#define WLAN_RTS_LEN_TH 0xFF
#endif

#ifndef WLAN_RTS_MAX_AGG_PKT_LIMIT
#define WLAN_RTS_MAX_AGG_PKT_LIMIT 0x20
#endif

#ifndef WLAN_RTS_TX_TIME_TH
#define WLAN_RTS_TX_TIME_TH 0x08
#endif

#ifndef WLAN_RXPKT_MAX_SZ
#define WLAN_RXPKT_MAX_SZ 12288
#endif

#ifndef WLAN_RXPKT_MAX_SZ_512
#define WLAN_RXPKT_MAX_SZ_512 (WLAN_RXPKT_MAX_SZ >> 9)
#endif

#ifndef WLAN_RX_FILTER0
#define WLAN_RX_FILTER0 0xFFFF
#endif

#ifndef WLAN_RX_FILTER1
#define WLAN_RX_FILTER1 0x0FFF
#endif

#ifndef WLAN_RX_FILTER2
#define WLAN_RX_FILTER2 0xFFFF
#endif

#ifndef WLAN_CCK_RX_TSF
#define WLAN_CCK_RX_TSF 0x30
#endif

#ifndef WLAN_OFDM_RX_TSF
#define WLAN_OFDM_RX_TSF 0x30
#endif

#ifndef WLAN_RX_TSF_CFG
#define WLAN_RX_TSF_CFG (WLAN_CCK_RX_TSF | (WLAN_OFDM_RX_TSF) << 8)
#endif

#ifndef WLAN_SIFS_CCK_CONT_TX
#define WLAN_SIFS_CCK_CONT_TX 0xA
#endif

#ifndef WLAN_SIFS_OFDM_CONT_TX
#define WLAN_SIFS_OFDM_CONT_TX 0xE
#endif

#ifndef BIT_SHIFT_SIFS_OFDM_CTX
#define BIT_SHIFT_SIFS_OFDM_CTX 8
#endif

#ifndef WLAN_SIFS_CCK_TRX
#define WLAN_SIFS_CCK_TRX 0x10
#endif

#ifndef BIT_SHIFT_SIFS_CCK_TRX
#define BIT_SHIFT_SIFS_CCK_TRX 16
#endif

#ifndef WLAN_SIFS_OFDM_TRX
#define WLAN_SIFS_OFDM_TRX 0x10
#endif

#ifndef BIT_SHIFT_SIFS_OFDM_TRX
#define BIT_SHIFT_SIFS_OFDM_TRX 24
#endif

#ifndef WLAN_SIFS_CFG
#define WLAN_SIFS_CFG (WLAN_SIFS_CCK_CONT_TX |  			(WLAN_SIFS_OFDM_CONT_TX << BIT_SHIFT_SIFS_OFDM_CTX) |  			(WLAN_SIFS_CCK_TRX << BIT_SHIFT_SIFS_CCK_TRX) |  			(WLAN_SIFS_OFDM_TRX << BIT_SHIFT_SIFS_OFDM_TRX))
#endif

#ifndef WLAN_SLOT_TIME
#define WLAN_SLOT_TIME 0x09
#endif

#ifndef WLAN_TBTT_PROHIBIT
#define WLAN_TBTT_PROHIBIT 0x04
#endif

#ifndef WLAN_TBTT_HOLD_TIME
#define WLAN_TBTT_HOLD_TIME 0x064
#endif

#ifndef BIT_SHIFT_TBTT_HOLD_TIME_AP
#define BIT_SHIFT_TBTT_HOLD_TIME_AP 8
#endif

#ifndef WLAN_TBTT_TIME
#define WLAN_TBTT_TIME (WLAN_TBTT_PROHIBIT | 			(WLAN_TBTT_HOLD_TIME << BIT_SHIFT_TBTT_HOLD_TIME_AP))
#endif

#ifndef WLAN_TX_FUNC_CFG1
#define WLAN_TX_FUNC_CFG1 0x30
#endif

#ifndef WLAN_TX_FUNC_CFG2
#define WLAN_TX_FUNC_CFG2 0x30
#endif

#ifndef WLAN_VI_TXOP_LIMIT
#define WLAN_VI_TXOP_LIMIT 0x3BC
#endif

#ifndef WLAN_VO_TXOP_LIMIT
#define WLAN_VO_TXOP_LIMIT 0x186
#endif

/* Параметры RTL8821C (rtw8821c_hw_spec) и PCIe-строки таблиц страниц и очередей
 * (page_table_8821c[1], rqpn_table_8821c[1]). */
#define RTW8821C_TXFF_SIZE 65536
#define RTW8821C_RXFF_SIZE 16384
#define RTW8821C_RSVD_DRV_PG_NUM 8
#define RTW8821C_CSI_BUF_PG_NUM 0
#define RTW8821C_PCIE_PG_HQ 16
#define RTW8821C_PCIE_PG_NQ 16
#define RTW8821C_PCIE_PG_LQ 16
#define RTW8821C_PCIE_PG_EXQ 14
#define RTW8821C_PCIE_PG_GAPQ 1
#define RTW8821C_PCIE_DMA_MAP_VO 2
#define RTW8821C_PCIE_DMA_MAP_VI 2
#define RTW8821C_PCIE_DMA_MAP_BE 1
#define RTW8821C_PCIE_DMA_MAP_BK 1
#define RTW8821C_PCIE_DMA_MAP_MG 0
#define RTW8821C_PCIE_DMA_MAP_HI 3
