#!/usr/bin/env python3
"""Сверяет ПОРЯДОК и АДРЕСА записей в регистры функций инициализации MAC драйвера
(arch/x86_64/rtw8821ce.c) с оригинальными функциями Linux-драйвера rtw88.

Значения не сравниваются (их проверяет test-rtw по эталонной модели); сравниваются
операции и регистры, включая смещения. Расхождения, которые объясняются ветками
для других шин (USB, SDIO), перечислены явно: любое другое расхождение — ошибка.

Использование: tools/check_rtw8821c_mac_sequence.py /путь/к/rtw88-master
"""
import re
import sys

root = sys.argv[1].rstrip("/")
mac = open(root + "/mac.c", encoding="utf-8").read()
c88 = open(root + "/rtw8821c.c", encoding="utf-8").read()
mine = open("arch/x86_64/rtw8821ce.c", encoding="utf-8").read()

def body(text, name):
    m = re.search(r"^(?:static\s+)?(?:int|void)\s+%s\(.*?\n\}\n" % re.escape(name), text, re.S | re.M)
    if not m:
        sys.exit("не найдена функция " + name)
    return m.group(0)

OPS88 = {"rtw_write8": "w8", "rtw_write16": "w16", "rtw_write32": "w32", "rtw_write8_set": "set8",
         "rtw_write8_clr": "clr8", "rtw_write32_set": "set32", "rtw_write32_clr": "clr32"}
OPSME = {"w8": "w8", "w16": "w16", "w32": "w32", "rtw_set8": "set8", "rtw_clr8": "clr8",
         "rtw_set32": "set32", "rtw_clr32": "clr32"}

def seq88(b):
    return [(OPS88[m.group(1)], re.sub(r"\s+", "", m.group(2)))
            for m in re.finditer(r"\b(rtw_write(?:8|16|32)(?:_set|_clr)?)\(\s*rtwdev\s*,\s*([A-Z0-9_]+(?:\s*\+\s*\d+)?)", b)]

def seqme(b):
    return [(OPSME[m.group(1)], re.sub(r"\s+", "", m.group(2)))
            for m in re.finditer(r"\b(w8|w16|w32|rtw_set8|rtw_clr8|rtw_set32|rtw_clr32)\(\s*([A-Z0-9_]+(?:\s*\+\s*\d+)?)", b)]

# (функция rtw88, текст, функция порта, операции rtw88, которых для PCIe нет)
CASES = [
    ("txdma_queue_mapping", mac, "rtw_txdma_queue_mapping",
     [("w32", "REG_SDIO_TX_CTRL"), ("set8", "REG_TXDMA_PQ_MAP")]),            # ветки SDIO и USB
    ("__priority_queue_cfg", mac, "rtw_priority_queue_cfg",
     [("w8", "REG_AUTO_LLT_V1+3"), ("set8", "REG_TXDMA_OFFSET_CHK+1")]),      # ветка USB
    ("init_h2c", mac, "rtw_init_h2c", []),
    ("rtw8821c_mac_init", c88, "rtw8821c_mac_init_chip", []),
    ("rtw_drv_info_cfg", mac, "rtw_drv_info_cfg", []),
]
# ---- выбор канала: из оригинала убираются ветки, которые не переносились (20 МГц, без SRRC) ----
def match_brace(t, i):
    d = 0
    for j in range(i, len(t)):
        d += t[j] == "{"
        d -= t[j] == "}"
        if d == 0:
            return j
    sys.exit("не сходятся скобки")

def strip_srrc(t):
    while True:
        m = re.search(r"if \(rtw_regd_srrc\(rtwdev\)\)\s*\{", t)
        if not m:
            return t
        end = match_brace(t, m.end() - 1) + 1
        rest = re.sub(r"^\s*else\s*", " ", t[end:])
        t = t[:m.start()] + rest

def strip_wide(t):
    # цепочка if (bw == 40) ... else if (bw == 80) ... else: остаётся только ветка else (20 МГц)
    while True:
        m = re.search(r"if \(bw == RTW_CHANNEL_WIDTH_(?:40|80)\)\s*\{", t)
        if not m:
            break
        end = match_brace(t, m.end() - 1) + 1
        t = t[:m.start()] + re.sub(r"^\s*else\s*", " ", t[end:])
    while True:
        m = re.search(r"case RTW_CHANNEL_WIDTH_(?:40|80|5|10):", t)
        if not m:
            return t
        d, j = 0, m.start()
        while not (t[j] == "}" and d == 0):
            d += t[j] == "{"
            d -= t[j] == "}"
            j += 1
        t = t[:m.start()] + t[j:]

RE88 = re.compile(r"\b(?:(rtw_write(?:8|16|32)(?:_set|_clr)?)\(\s*rtwdev\s*,\s*([A-Z0-9_]+(?:\s*\+\s*\d+)?)"
                  r"|rtw_write32_mask\(\s*rtwdev\s*,\s*([A-Z0-9_]+)"
                  r"|rtw_write_rf\(\s*rtwdev\s*,\s*RF_PATH_A\s*,\s*([A-Za-z0-9_]+))")
REME = re.compile(r"\b(w8|w16|w32|rtw_set8|rtw_clr8|rtw_set32|rtw_clr32|rtw_write32_mask|rtw_write_rf)\(\s*([A-Za-z0-9_]+(?:\s*\+\s*\d+)?)")

def chan88(b):
    out = []
    for m in RE88.finditer(strip_wide(strip_srrc(b))):
        if m.group(1):
            out.append((OPS88[m.group(1)], re.sub(r"\s+", "", m.group(2))))
        elif m.group(3):
            out.append(("m32", m.group(3)))
        else:
            out.append(("rf", m.group(4)))
    return out

def chanme(b):
    table = dict(OPSME, rtw_write32_mask="m32", rtw_write_rf="rf")
    return [(table[m.group(1)], re.sub(r"\s+", "", m.group(2))) for m in REME.finditer(b)]

CHAN_CASES = [
    ("rtw8821c_set_channel_bb", c88, "rtw8821c_set_channel_bb_chan"),
    ("rtw8821c_set_channel_bb_swing", c88, "rtw8821c_set_channel_bb_swing_chan"),
    ("rtw_set_channel_mac", mac, "rtw_set_channel_mac_chan"),
    ("rtw8821c_set_channel_rf", c88, "rtw8821c_set_channel_rf_chan"),
    ("rtw8821c_set_channel_rxdfir", c88, "rtw8821c_set_channel_rxdfir_chan"),
    ("rtw8821c_switch_rf_set", c88, "rtw8821c_switch_rf_set_chan"),
]
chan_bad = 0
for name, src, fn in CHAN_CASES:
    a = chan88(body(src, name))
    b = chanme(body(mine, fn))
    ok = a == b
    print("%-32s rtw88 %2d  порт %2d  %s" % (name, len(a), len(b), "OK" if ok else "РАСХОЖДЕНИЕ"))
    if not ok:
        chan_bad += 1
        import difflib
        for l in difflib.unified_diff(["%s %s" % x for x in a], ["%s %s" % x for x in b], lineterm="", n=0):
            print("    ", l)

bad = 0
for name, src, fn, skipped in CASES:
    a = seq88(body(src, name))
    b = seqme(body(mine, fn))
    expect = list(a)
    for s in skipped:
        expect.remove(s)       # такой операции для PCIe быть не должно
    ok = expect == b
    print("%-22s rtw88 %2d (из них только для USB/SDIO: %d)  порт %2d  %s"
          % (name, len(a), len(skipped), len(b), "OK" if ok else "РАСХОЖДЕНИЕ"))
    if not ok:
        bad += 1
        for x, y in zip(expect, b):
            if x != y:
                print("   первое различие: rtw88", x, "порт", y)
                break
sys.exit(1 if bad or chan_bad else 0)
