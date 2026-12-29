#!/usr/bin/env python3
"""Переносит определения регистров и констант, нужные порту выбора канала RTL8821C, из заголовков Linux-драйвера rtw88 в arch/x86_64/rtw8821c_chan_defs.inc БЕЗ ручной
перепечатки.

Набор имён берётся из тел функций rtw88, которые портируются (список ниже), затем
замыкается по зависимостям (макрос может ссылаться на другие макросы).

Использование: tools/gen_rtw8821c_chan_defs.py /путь/к/rtw88-master
"""
import glob
import re
import sys

root = sys.argv[1].rstrip("/")

FUNCS = [  # (файл, имя функции)
    ("rtw8821c.c", "rtw8821c_set_channel_bb"), ("rtw8821c.c", "rtw8821c_set_channel_rf"),
    ("rtw8821c.c", "rtw8821c_set_channel_rxdfir"), ("rtw8821c.c", "rtw8821c_set_channel_bb_swing"),
    ("rtw8821c.c", "rtw8821c_switch_rf_set"), ("mac.c", "rtw_set_channel_mac"),
]

def body(path, name):
    t = open(root + "/" + path, encoding="utf-8").read()
    m = re.search(r"^(?:static\s+)?(?:int|void)\s+%s\(.*?\n\}\n" % re.escape(name), t, re.S | re.M)
    if not m:
        sys.exit("не найдена функция %s" % name)
    return m.group(0)

idents = set()
for f, n in FUNCS:
    for w in re.findall(r"\b[A-Z][A-Z0-9_]{2,}\b", body(f, n)):
        idents.add(w)

# Имена, которые в rtw88 приходят не из тел функций, а из полей chip info:
# .page_size = TX_PAGE_SIZE (rtw_set_trx_fifo_info использует chip->page_size).
idents |= {"RF_LUTDBG", "RF_XTALX2", "RF_LUTWE2", "RF_LUTWA", "RF_LUTWD0"}

# все #define из заголовков (с продолжением строк)
defs, order = {}, []
for h in sorted(glob.glob(root + "/*.h")):
    txt = open(h, encoding="utf-8", errors="ignore").read().replace("\\\n", " ")
    for m in re.finditer(r"^[ \t]*#[ \t]*define[ \t]+([A-Za-z_]\w*)(\([^)]*\))?[ \t]+(.+?)[ \t]*(?:/\*.*?\*/)?[ \t]*$",
                         txt, re.M):
        name, args, val = m.group(1), m.group(2) or "", m.group(3).strip()
        if name not in defs:
            defs[name] = (args, val)
            order.append(name)

# замыкание по зависимостям
need, stack = [], [i for i in idents if i in defs]
seen = set()
def visit(n):
    if n in seen or n not in defs:
        return
    seen.add(n)
    for w in re.findall(r"\b[A-Za-z_]\w*\b", defs[n][1]):
        if w != n:
            visit(w)
    need.append(n)
for i in sorted(stack):
    visit(i)

skip = {"BIT", "BIT_ULL", "GENMASK"}
out = ["""/* arch/x86_64/rtw8821c_chan_defs.inc — константы выбора канала RTL8821C.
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
"""]
for n in need:
    if n in skip:
        continue
    args, val = defs[n]
    out.append("#ifndef %s\n#define %s%s %s\n#endif\n" % (n, n, args, val))
out.append("#define RTW8821C_RF_BASE_A %s" % re.search(r"\.rf_base_addr\s*=\s*\{(0x[0-9A-Fa-f]+)", open(root + "/rtw8821c.c", encoding="utf-8").read()).group(1))
_c = open(root + "/rtw8821c.c", encoding="utf-8").read()
_m = re.search(r"u32 swing2setting\[4\] = \{(.*?)\};", _c)
out.append("static const uint16_t rtw8821c_swing2setting[4] = { %s };" % _m.group(1).strip())
_m = re.search(r"switch \(efuse->rfe_option\) \{(.*?)hal->rfe_btg = true;", _c, re.S)
cases = re.findall(r"case (0x[0-9a-fA-F]+):", _m.group(1))
out.append("/* RFE-опции с антенным путём BTG (hal->rfe_btg) */\n#define RTW8821C_RFE_IS_BTG(o) (%s)"
           % " || ".join("(o) == %s" % x for x in cases))
open("arch/x86_64/rtw8821c_chan_defs.inc", "w", encoding="utf-8").write("\n".join(out) + "\n")
missing = sorted(i for i in idents if i not in defs)
print("определений:", len(need), " имена без #define (локальные/типы):", len(missing))
print(" ".join(missing))
