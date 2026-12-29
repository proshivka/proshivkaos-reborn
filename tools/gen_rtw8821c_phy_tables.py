#!/usr/bin/env python3
"""Переносит таблицы PHY RTL8821C (MAC, AGC, AGC-BTG, BB, RF-A) из Linux-драйвера
rtw88 (rtw8821c_table.c) в arch/x86_64/rtw8821c_phy_tables.inc БЕЗ ручной
перепечатки. Таблицы мощности (bb_pg, txpwr_lmt) намеренно не берутся: они
нужны при выборе канала, а не при инициализации радио.

Использование: tools/gen_rtw8821c_phy_tables.py /путь/к/rtw8821c_table.c
"""
import re
import sys

WANTED = ["rtw8821c_mac", "rtw8821c_agc", "rtw8821c_agc_btg_type2",
          "rtw8821c_bb", "rtw8821c_rf_a"]

text = open(sys.argv[1], encoding="utf-8").read()
out = ["""/* arch/x86_64/rtw8821c_phy_tables.inc — таблицы PHY RTL8821C.
 *
 * ПОЛУЧЕНО АВТОМАТИЧЕСКИ скриптом tools/gen_rtw8821c_phy_tables.py из
 * rtw8821c_table.c Linux-драйвера rtw88 (ничего не правилось вручную).
 * Формат: массив пар u32. Пара (addr, data) — запись в регистр; пара, у которой
 * старший бит первого слова 0x80000000 (pos) или 0x40000000 (neg), —
 * условие IF/ELIF/ELSE/ENDIF (см. rtw_parse_tbl_phy_cond в rtw88 phy.c).
 *
 * SPDX-License-Identifier: GPL-2.0 OR BSD-3-Clause
 * Copyright(c) 2018-2019  Realtek Corporation
 */
"""]
for name in WANTED:
    m = re.search(r"static const u32 %s\[\] = \{\n(.*?)\n\};" % re.escape(name), text, re.S)
    if not m:
        sys.exit("не найден массив " + name)
    body = m.group(1)
    out.append("static const uint32_t %s[] = {\n%s\n};\n#define %s_COUNT (sizeof %s / sizeof %s[0])\n"
               % (name, body, name.upper(), name, name))
open("arch/x86_64/rtw8821c_phy_tables.inc", "w", encoding="utf-8").write("\n".join(out))
print("ok")
