#!/usr/bin/env python3
"""Переносит определения регистров и констант, нужные порту rtw_mac_init() для RTL8821C
(PCIe), из заголовков Linux-драйвера rtw88 в arch/x86_64/rtw8821c_mac_defs.inc БЕЗ ручной
перепечатки.

Набор имён берётся из тел функций rtw88, которые портируются (список ниже), затем
замыкается по зависимостям (макрос может ссылаться на другие макросы).

Использование: tools/gen_rtw8821c_mac_defs.py /путь/к/rtw88-master
"""
import glob
import re
import sys

root = sys.argv[1].rstrip("/")

FUNCS = [  # (файл, имя функции)
    ("mac.c", "txdma_queue_mapping"), ("mac.c", "rtw_set_trx_fifo_info"),
    ("mac.c", "__priority_queue_cfg"), ("mac.c", "priority_queue_cfg"),
    ("mac.c", "init_h2c"), ("mac.c", "rtw_drv_info_cfg"), ("mac.c", "rtw_init_trx_cfg"),
    ("rtw8821c.c", "rtw8821c_mac_init"),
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
idents.add("TX_PAGE_SIZE")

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
out = ["""/* arch/x86_64/rtw8821c_mac_defs.inc — константы для rtw_mac_init() RTL8821C.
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
"""]
for n in need:
    if n in skip:
        continue
    args, val = defs[n]
    out.append("#ifndef %s\n#define %s%s %s\n#endif\n" % (n, n, args, val))
# параметры чипа и PCIe-строки таблиц страниц/очередей из rtw8821c.c (индекс [1] — PCIe)
c = open(root + "/rtw8821c.c", encoding="utf-8").read()
mainh = open(root + "/main.h", encoding="utf-8").read()
dma = {n: int(v) for n, v in re.findall(r"(RTW_DMA_MAPPING_\w+)\s*=\s*(\d+)", mainh)}

def chip_const(field):
    m = re.search(r"\.%s\s*=\s*(\d+)\s*," % field, c)
    if not m:
        sys.exit("нет поля .%s в rtw8821c.c" % field)
    return int(m.group(1))

def table_row(name, idx):
    m = re.search(r"static const struct \w+ %s\[\] = \{\n(.*?)\n\};" % name, c, re.S)
    body = re.sub(r"/\*.*?\*/", "", m.group(1), flags=re.S)
    rows = re.findall(r"\{([^{}]*)\}", body)
    return [x.strip() for x in rows[idx].replace("\n", " ").split(",") if x.strip()]

pg = table_row("page_table_8821c", 1)        # hq, nq, lq, exq, gapq
rq = [dma[x] for x in table_row("rqpn_table_8821c", 1)]   # vo, vi, be, bk, mg, hi
assert len(pg) == 5 and len(rq) == 6
out.append("""/* Параметры RTL8821C (rtw8821c_hw_spec) и PCIe-строки таблиц страниц и очередей
 * (page_table_8821c[1], rqpn_table_8821c[1]). */""")
for n, f in (("TXFF_SIZE", "txff_size"), ("RXFF_SIZE", "rxff_size"),
             ("RSVD_DRV_PG_NUM", "rsvd_drv_pg_num"), ("CSI_BUF_PG_NUM", "csi_buf_pg_num")):
    out.append("#define RTW8821C_%s %d" % (n, chip_const(f)))
for n, v in zip(("HQ", "NQ", "LQ", "EXQ", "GAPQ"), pg):
    out.append("#define RTW8821C_PCIE_PG_%s %s" % (n, v))
for n, v in zip(("VO", "VI", "BE", "BK", "MG", "HI"), rq):
    out.append("#define RTW8821C_PCIE_DMA_MAP_%s %d" % (n, v))
open("arch/x86_64/rtw8821c_mac_defs.inc", "w", encoding="utf-8").write("\n".join(out) + "\n")
missing = sorted(i for i in idents if i not in defs)
print("определений:", len(need), " имена без #define (локальные/типы):", len(missing))
print(" ".join(missing))
