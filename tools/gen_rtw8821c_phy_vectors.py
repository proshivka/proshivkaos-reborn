#!/usr/bin/env python3
"""Эталонные последовательности записей PHY RTL8821C для хостового теста.

Независимо от драйвера на C (и от .inc, который из таблиц получает генератор
gen_rtw8821c_phy_tables.py) заново разбирает ИСХОДНЫЙ rtw8821c_table.c и
вычисляет, что rtw_phy_load_tables() из rtw88 должен записать для заданных
(ревизия кристалла, тип корпуса, RFE): число записей, число событий и хэш
последовательности. Тест на C прогоняет драйвер и сверяет те же числа.

Использование: tools/gen_rtw8821c_phy_vectors.py /путь/к/rtw8821c_table.c
Результат: tools/rtw8821c_phy_vectors.inc
"""
import re
import sys

src = open(sys.argv[1], encoding="utf-8").read()

def table(name):
    m = re.search(r"static const u32 %s\[\] = \{\n(.*?)\n\};" % re.escape(name), src, re.S)
    words = [int(x, 16) for x in re.findall(r"0x[0-9A-Fa-f]+", m.group(1))]
    assert len(words) % 2 == 0
    return list(zip(words[0::2], words[1::2]))

MAC, BB, AGC = table("rtw8821c_mac"), table("rtw8821c_bb"), table("rtw8821c_agc")
BTG, RF = table("rtw8821c_agc_btg_type2"), table("rtw8821c_rf_a")

def run_table(pairs, cfg, drv, ev):
    """rtw_parse_tbl_phy_cond(): возвращает число вызванных cfg."""
    pos = (0, 0, 0, 0)               # rfe, intf, pkg, cut условия
    matched, skipped, n = True, False, 0
    for a, b in pairs:
        if a & 0x80000000:
            branch = (a >> 28) & 3
            if branch == 3:
                matched, skipped = True, False
            elif branch == 2:
                matched = False if skipped else True
            else:
                pos = (a & 0xFF, (a >> 8) & 0xF, (a >> 12) & 0xF, (a >> 24) & 0xF)
        elif a & 0x40000000:
            if not skipped:
                rfe, intf, pkg, cut = pos
                ok = True
                if cut and cut != drv["cut"]: ok = False
                elif pkg and pkg != drv["pkg"]: ok = False
                elif intf and intf != drv["intf"]: ok = False
                elif rfe != drv["rfe"]: ok = False
                if ok: matched, skipped = True, True
                else:  matched, skipped = False, False
            else:
                matched = False
        elif matched:
            cfg(a, b, ev)
            n += 1
    return n

def cfg_mac(a, d, ev): ev.append((8, a, d & 0xFF))
def cfg_agc(a, d, ev): ev.append((32, a, d))
BB_DELAY = {0xFE: 50000, 0xFD: 5000, 0xFC: 1000, 0xFB: 50, 0xFA: 5, 0xF9: 1}
def cfg_bb(a, d, ev):
    if a in BB_DELAY: ev.append((0, 0, BB_DELAY[a]))
    else: ev.append((32, a, d))
def cfg_rf(a, d, ev):
    if a == 0xFFE: ev.append((0, 0, 50000))
    elif a == 0xFE: ev.append((0, 0, 100))
    else:
        v = (((a & 0xFF) << 20) | (d & 0xFFFFF)) & 0x0FFFFFFF
        ev.append((32, 0xC90, v)); ev.append((0, 0, 13)); ev.append((0, 0, 1))

def load_tables(cut, pkg, rfe_full):
    drv = {"cut": cut if cut else 15, "pkg": pkg if pkg else 15, "intf": 1, "rfe": rfe_full >> 3}
    rfe_option = rfe_full & 0x1F
    ev, n = [], 0
    n += run_table(MAC, cfg_mac, drv, ev)
    n += run_table(BB, cfg_bb, drv, ev)
    n += run_table(AGC, cfg_agc, drv, ev)
    if rfe_option in (2, 4):
        n += run_table(BTG, cfg_agc, drv, ev)
    if 0x28 <= rfe_full <= 0x2F: ev.append((32, 0xCB4, 0x00000073))
    elif rfe_full == 4:          ev.append((32, 0xCB4, 0x20000077))
    else:                        ev.append((32, 0xCB4, 0x10000077))
    n += run_table(RF, cfg_rf, drv, ev)
    return n, ev

def fnv(ev):
    h = 2166136261
    for w, a, v in ev:
        for x in (w, a, v):
            for i in range(4):
                h ^= (x >> (8 * i)) & 0xFF
                h = (h * 16777619) & 0xFFFFFFFF
    return h

# (ревизия, корпус, байт RFE): реальные сочетания и покрытие веток
VECTORS = [
    (3, 0, 0x00),   # cut D, RFE 0
    (3, 0, 0x02),   # cut D, RFE 2: + AGC-BTG
    (3, 1, 0x24),   # cut D, корпус 1, RFE 4
    (1, 0, 0x06),   # cut B, RFE 6
    (0, 0, 0x04),   # cut A (=15), RFE 4: RFE_CTRL8 = 0x20000077
    (2, 1, 0x00),   # cut C, корпус 1
    (3, 1, 0x2A),   # только ветка RFE_CTRL8 = 0x73 (RFE 0xA не поддерживается)
    # Сочетания, которых в железе не бывает (корпус следует из бита 5 байта RFE),
    # но которые отличают проверку корпуса от проверки одного RFE:
    (3, 0, 0x20),   # RFE>>3 = 4, корпус 0: IF (корпус 1, RFE 4) НЕ должен сработать
    (3, 0, 0x24),   # то же, плюс AGC-BTG
    (3, 1, 0x20),   # корпус 1, RFE>>3 = 4: IF срабатывает без AGC-BTG
    (3, 0, 0x2A),   # RFE>>3 = 5, корпус 0: ELIF (корпус 1, RFE 5) НЕ должен сработать
]

out = ["/* tools/rtw8821c_phy_vectors.inc — ПОЛУЧЕНО скриптом tools/gen_rtw8821c_phy_vectors.py\n"
       " * из rtw8821c_table.c (rtw88). Не править вручную. */\n",
       "static const struct {\n    unsigned cut, pkg, rfe_full;\n    uint32_t cfg_count, events, hash;\n} phy_vectors[] = {\n"]
for cut, pkg, rfe in VECTORS:
    n, ev = load_tables(cut, pkg, rfe)
    out.append("    { %d, %d, 0x%02X, %d, %d, 0x%08Xu },\n" % (cut, pkg, rfe, n, len(ev), fnv(ev)))
    print("cut=%d pkg=%d rfe=0x%02X: cfg=%d events=%d hash=0x%08X" % (cut, pkg, rfe, n, len(ev), fnv(ev)))
out.append("};\n")
open("tools/rtw8821c_phy_vectors.inc", "w", encoding="utf-8").write("".join(out))
