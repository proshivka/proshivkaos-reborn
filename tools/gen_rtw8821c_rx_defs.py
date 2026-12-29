#!/usr/bin/env python3
"""Переносит константы приёма (RX) RTL8821C из Linux-драйвера rtw88 в
arch/x86_64/rtw8821c_rx_defs.inc БЕЗ ручной перепечатки:

  * маски полей RX-дескриптора (rx.h);
  * параметры кольца приёма: маски индексов, адрес регистра, размер тега (pci.h);
  * размеры дескрипторов (rtw8821c.c: .rx_pkt_desc_sz, .rx_buf_desc_sz);
  * скорости дескриптора (enum rtw_trx_desc_rate в main.h) и их число;
  * поля PHY-статуса (слово и маска из GET_PHY_STAT_*), маски индекса LNA;
  * таблицы усиления LNA для пересчёта CCK-уровня сигнала (rtw8821c.c).

Использование: tools/gen_rtw8821c_rx_defs.py /путь/к/rtw88-master
"""
import re
import sys

root = sys.argv[1].rstrip("/")
rd = lambda f: open(root + "/" + f, encoding="utf-8", errors="ignore").read()
rxh, pcih, mainh, c88, h88 = rd("rx.h"), rd("pci.h"), rd("main.h"), rd("rtw8821c.c"), rd("rtw8821c.h")

out = ["""/* arch/x86_64/rtw8821c_rx_defs.inc — константы приёма (RX) RTL8821C.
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
"""]

def need(pattern, text, what):
    m = re.search(pattern, text, re.M | re.S)
    if not m:
        sys.exit("не найдено: " + what)
    return m

# 1. маски полей RX-дескриптора (копируются как есть)
for m in re.finditer(r"^#define\s+(RTW_RX_DESC_W\d_\w+)\s+((?:GENMASK|BIT)\([^)]*\))", rxh, re.M):
    out.append("#define %s %s" % (m.group(1), m.group(2)))
out.append("#define RTW_RX_DESC_ENC_NONE %s" % need(r"RX_DESC_ENC_NONE\s*=\s*(\d+)", rxh, "RX_DESC_ENC_NONE").group(1))

# 2. кольцо приёма
for name in ("TRX_BD_IDX_MASK", "TRX_BD_HW_IDX_MASK"):
    out.append("#define RTW_%s %s" % (name, need(r"^#define\s+%s\s+(GENMASK\([^)]*\))" % name, pcih, name).group(1)))
out.append("#define RTW_RX_TAG_MAX %s" % need(r"^#define\s+RX_TAG_MAX\s+(\d+)", pcih, "RX_TAG_MAX").group(1))
out.append("#define RTW_PCI_RXBD_IDX_MPDUQ %s" % need(r"^#define\s+RTK_PCI_RXBD_IDX_MPDUQ\s+(0x[0-9A-Fa-f]+)", pcih, "RXBD_IDX").group(1))
out.append("#define RTW_PCI_RX_BUF_SIZE %s" % need(r"^#define\s+RTK_PCI_RX_BUF_SIZE\s+(\([^)]*\))", pcih, "RX_BUF_SIZE").group(1))
out.append("#define RTW8821C_RX_PKT_DESC_SZ %s" % need(r"\.rx_pkt_desc_sz\s*=\s*(\d+)", c88, "rx_pkt_desc_sz").group(1))
out.append("#define RTW8821C_RX_BUF_DESC_SZ %s" % need(r"\.rx_buf_desc_sz\s*=\s*(\d+)", c88, "rx_buf_desc_sz").group(1))

# 3. скорости дескриптора и их число
em = need(r"enum rtw_trx_desc_rate \{(.*?)\n\};", mainh, "enum rtw_trx_desc_rate")
cur, rates = -1, {}
for name, val in re.findall(r"^\s*(DESC_\w+)\s*(?:=\s*(0x[0-9A-Fa-f]+|\d+))?\s*,", em.group(1), re.M):
    cur = int(val, 0) if val else cur + 1
    rates[name] = cur
assert "DESC_RATE_MAX" in rates, "в enum нет DESC_RATE_MAX"
for n in ("DESC_RATE11M", "DESC_RATEMCS0", "DESC_RATE_MAX"):
    out.append("#define RTW_%s %d" % (n, rates[n]))

# 4. PHY-статус: слово (индекс u32) и маска
def phy_field(name):
    m = need(r"#define\s+GET_PHY_STAT_%s\(phy_stat\)\s*\\\s*le32_get_bits\(\*\(\(__le32 \*\)\(phy_stat\) \+ (0x[0-9A-Fa-f]+|\d+)\),\s*((?:GENMASK|BIT)\([^)]*\))\)" % name, h88, name)
    return int(m.group(1), 0), m.group(2)
for fld in ("P0_VGA", "P0_LNA_L", "P0_LNA_H", "P1_PWDB_A", "P1_RF_MODE", "P1_L_RXSC", "P1_HT_RXSC"):
    w, mask = phy_field(fld)
    out.append("#define RTW8821C_PHY_%s_W %d\n#define RTW8821C_PHY_%s_MASK %s" % (fld, w, fld, mask))
out.append("#define RTW8821C_BIT_LNA_H_MASK %s" % need(r"^#define BIT_LNA_H_MASK\s+(BIT\([^)]*\))", h88, "BIT_LNA_H_MASK").group(1))
out.append("#define RTW8821C_BIT_LNA_L_MASK %s" % need(r"^#define BIT_LNA_L_MASK\s+(GENMASK\([^)]*\))", h88, "BIT_LNA_L_MASK").group(1))

# 5. таблицы усиления LNA
for i in (0, 1):
    m = need(r"static const s8 lna_gain_table_%d\[\d+\] = \{(.*?)\};" % i, c88, "lna_gain_table_%d" % i)
    vals = [int(x) for x in re.findall(r"-?\d+", m.group(1))]
    out.append("static const int8_t rtw8821c_lna_gain_table_%d[%d] = { %s };" % (i, len(vals), ", ".join(map(str, vals))))

open("arch/x86_64/rtw8821c_rx_defs.inc", "w", encoding="utf-8").write("\n".join(out) + "\n")
print("готово: %d определений" % len(out))
