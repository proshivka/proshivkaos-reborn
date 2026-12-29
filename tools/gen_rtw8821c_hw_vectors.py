#!/usr/bin/env python3
"""Эталоны для хостового теста драйвера RTL8821CE (стадии питания, колец DMA, MSI),
вычисленные НЕЗАВИСИМО от драйвера прямо из исходников Linux-драйвера rtw88:

  * последовательность включения питания для PCIe и ревизии D — из таблиц
    trans_carddis_to_cardemu_8821c и trans_cardemu_to_act_8821c (rtw8821c.c);
  * адреса регистров колец и прерываний — из pci.h.

Использование: tools/gen_rtw8821c_hw_vectors.py /путь/к/rtw88-master
Результат: tools/rtw8821c_hw_vectors.inc
"""
import re
import sys

root = sys.argv[1].rstrip("/")
c = open(root + "/rtw8821c.c", encoding="utf-8").read()
pci = open(root + "/pci.h", encoding="utf-8").read()

CUT_D = 1 << (3 + 1)          # cut_version_to_mask(RTW_CHIP_VER_CUT_D)
INTF_PCI = 1 << 2             # RTW_PWR_INTF_PCI_MSK

ENV = {
    "RTW_PWR_CUT_TEST_MSK": 1, "RTW_PWR_CUT_A_MSK": 2, "RTW_PWR_CUT_B_MSK": 4,
    "RTW_PWR_CUT_C_MSK": 8, "RTW_PWR_CUT_D_MSK": 16, "RTW_PWR_CUT_E_MSK": 32,
    "RTW_PWR_CUT_F_MSK": 64, "RTW_PWR_CUT_G_MSK": 128, "RTW_PWR_CUT_ALL_MSK": 0xFF,
    "RTW_PWR_INTF_SDIO_MSK": 1, "RTW_PWR_INTF_USB_MSK": 2, "RTW_PWR_INTF_PCI_MSK": 4,
    "RTW_PWR_INTF_ALL_MSK": 15,
    "RTW_PWR_ADDR_MAC": 0, "RTW_PWR_ADDR_USB": 1, "RTW_PWR_ADDR_PCIE": 2, "RTW_PWR_ADDR_SDIO": 3,
    "RTW_PWR_CMD_READ": 0, "RTW_PWR_CMD_WRITE": 1, "RTW_PWR_CMD_POLLING": 2,
    "RTW_PWR_CMD_DELAY": 3, "RTW_PWR_CMD_END": 4,
    "RTW_PWR_DELAY_US": 0, "RTW_PWR_DELAY_MS": 1,
}

def num(expr):
    e = re.sub(r"BIT\(\s*(\d+)\s*\)", r"(1<<\1)", expr.strip())
    return eval(e, {"__builtins__": {}}, ENV)

def table(name):
    m = re.search(r"static const struct rtw_pwr_seq_cmd %s\[\] = \{\n(.*?)\n\};" % re.escape(name), c, re.S)
    body = m.group(1)
    out = []
    for ent in re.findall(r"\{([^{}]*)\}", body):
        f = [x.strip() for x in ent.replace("\n", " ").split(",")]
        if len(f) != 7:
            continue
        off, cut, intf, base, cmd, mask, val = (num(x) for x in f)
        out.append(dict(off=off, cut=cut, intf=intf, base=base, cmd=cmd, mask=mask, val=val))
    return out

enable = table("trans_carddis_to_cardemu_8821c") + table("trans_cardemu_to_act_8821c")
ops = [e for e in enable if (e["intf"] & INTF_PCI) and (e["cut"] & CUT_D)
       and e["cmd"] in (1, 2)]
for e in ops:
    assert e["base"] in (0, 2), "неожиданная база адреса"   # MAC / PCIE: для PCIe смещение то же

# Правила имитации регистров в тесте (те же, что в tools/rtw8821ce_test.c):
#   чтение 0x0005 возвращает память без бита 0 (бит «ON/OFF MAC» сбрасывается сам),
#   чтение 0x0006 возвращает память с битом 1 (питание готово).
def mock_read(mem, off):
    v = mem.get(off, 0)
    if off == 0x0005: v &= ~0x01
    if off == 0x0006: v |= 0x02
    return v & 0xFF

mem, writes, polls = {}, [], []
for e in ops:
    if e["cmd"] == 1:
        v = (mock_read(mem, e["off"]) & ~e["mask"] & 0xFF) | (e["val"] & e["mask"])
        mem[e["off"]] = v & 0xFF
        writes.append((e["off"], v & 0xFF))
    else:
        polls.append((len(writes), e["off"], e["mask"], e["val"] & e["mask"]))

# адреса из pci.h
def pdef(name):
    m = re.search(r"#define\s+%s\s+(0x[0-9A-Fa-f]+|\d+)" % name, pci)
    return int(m.group(1), 0)

PCI_NAMES = ["RTK_PCI_CTRL", "RTK_PCI_TXBD_DESA_BCNQ", "RTK_PCI_TXBD_DESA_H2CQ",
             "RTK_PCI_TXBD_DESA_MGMTQ", "RTK_PCI_TXBD_DESA_BKQ", "RTK_PCI_TXBD_DESA_BEQ",
             "RTK_PCI_TXBD_DESA_VIQ", "RTK_PCI_TXBD_DESA_VOQ", "RTK_PCI_TXBD_DESA_HI0Q",
             "RTK_PCI_RXBD_DESA_MPDUQ", "RTK_PCI_TXBD_NUM_H2CQ", "RTK_PCI_TXBD_NUM_MGMTQ",
             "RTK_PCI_TXBD_NUM_BKQ", "RTK_PCI_TXBD_NUM_BEQ", "RTK_PCI_TXBD_NUM_VIQ",
             "RTK_PCI_TXBD_NUM_VOQ", "RTK_PCI_TXBD_NUM_HI0Q", "RTK_PCI_RXBD_NUM_MPDUQ",
             "RTK_PCI_TXBD_RWPTR_CLR", "RTK_PCI_TXBD_H2CQ_CSR",
             "RTK_PCI_HIMR0", "RTK_PCI_HISR0", "RTK_PCI_HIMR1", "RTK_PCI_HISR1",
             "RTK_PCI_HIMR3", "RTK_PCI_HISR3"]

def pbit(name):
    m = re.search(r"#define\s+%s\s+BIT\((\d+)\)" % name, pci)
    return 1 << int(m.group(1))

PCI_BITS = ["BIT_RST_TRXDMA_INTF", "BIT_RX_TAG_EN", "BIT_CLR_H2CQ_HOST_IDX", "BIT_CLR_H2CQ_HW_IDX"]

out = ["/* tools/rtw8821c_hw_vectors.inc — ПОЛУЧЕНО скриптом tools/gen_rtw8821c_hw_vectors.py\n"
       " * из rtw8821c.c и pci.h Linux-драйвера rtw88. Не править вручную. */\n\n",
       "/* Включение питания (PCIe, ревизия D): записи в порядке выполнения. */\n",
       "static const struct { uint16_t off; uint8_t val; } pwr_on_writes[] = {\n"]
for off, v in writes:
    out.append("    { 0x%04X, 0x%02X },\n" % (off, v))
out.append("};\n\n/* Ожидания: перед какой по счёту записью стоит опрос (offset, mask, value). */\n")
out.append("static const struct { unsigned after_writes; uint16_t off; uint8_t mask, val; } pwr_on_polls[] = {\n")
for n, off, mask, v in polls:
    out.append("    { %d, 0x%04X, 0x%02X, 0x%02X },\n" % (n, off, mask, v))
out.append("};\n\n")
for n in PCI_NAMES:
    out.append("#define V_%s 0x%Xu\n" % (n, pdef(n)))
for n in PCI_BITS:
    out.append("#define V_%s 0x%Xu\n" % (n, pbit(n)))

# ---------------------------------------------------------------------------
# Эталон rtw_mac_init() для PCIe/RTL8821C: модель, написанная ОТДЕЛЬНО от драйвера.
# Значения макросов вычисляются заново из заголовков rtw88 (не из .inc драйвера).
import glob

_obj, _fun = {}, {}
for _h in sorted(glob.glob(root + "/*.h")):
    _t = open(_h, encoding="utf-8", errors="ignore").read().replace("\\\n", " ")
    for _m in re.finditer(r"^[ \t]*#[ \t]*define[ \t]+([A-Za-z_]\w*)(\([^)]*\))?[ \t]+(.+?)[ \t]*(?:/\*.*?\*/)?[ \t]*$",
                          _t, re.M):
        _n, _a, _v = _m.group(1), _m.group(2), _m.group(3).strip()
        if _a:
            _fun.setdefault(_n, ([x.strip() for x in _a[1:-1].split(",")], _v))
        else:
            _obj.setdefault(_n, _v)

def _split_args(txt):
    args, depth, cur = [], 0, ""
    for ch in txt:
        if ch == "," and depth == 0:
            args.append(cur); cur = ""
        else:
            depth += ch == "("; depth -= ch == ")"; cur += ch
    args.append(cur)
    return [a.strip() for a in args]

def _expand(e, depth=0):
    assert depth < 40, e
    e = re.sub(r"\bBIT\(", "_BIT(", e)
    changed = True
    while changed:
        changed = False
        for name, (params, body) in _fun.items():
            m = re.search(r"\b%s\(" % re.escape(name), e)
            if not m:
                continue
            i, d = m.end(), 1
            while d:
                d += e[i] == "("; d -= e[i] == ")"; i += 1
            args = _split_args(e[m.end():i - 1])
            b = body
            for pn, av in zip(params, args):
                b = re.sub(r"\b%s\b" % re.escape(pn), "(" + av + ")", b)
            e = e[:m.start()] + "(" + b + ")" + e[i:]
            e = re.sub(r"\bBIT\(", "_BIT(", e)
            changed = True
    def sub(m):
        n = m.group(0)
        return "(" + _expand(_obj[n], depth + 1) + ")" if n in _obj else n
    return re.sub(r"\b[A-Za-z_]\w*\b", sub, e)

def cv(name_or_expr):
    e = _expand(name_or_expr)
    e = re.sub(r"\b(0[xX][0-9A-Fa-f]+|\d+)[uUlL]+\b", r"\1", e)
    e = re.sub(r"\(\s*(?:u8|u16|u32|u64)\s*\)", "", e)
    return eval(e, {"__builtins__": {}}, {"_BIT": lambda n: 1 << n})

LLT = cv("REG_AUTO_LLT_V1")
_mem = {}
_ev = []

def _rd(w, a):
    v = 0
    for i in range(w // 8):
        b = _mem.get(a + i, 0)
        if a + i == LLT:
            b &= ~1            # правило имитации: бит 0 AUTO_LLT_V1 сбрасывается сам
        v |= b << (8 * i)
    return v

def _wr(w, a, v):
    v &= (1 << w) - 1
    _ev.append((w, a, v))
    for i in range(w // 8):
        _mem[a + i] = (v >> (8 * i)) & 0xFF

def w8(a, v):  _wr(8, a, v)
def w16(a, v): _wr(16, a, v)
def w32(a, v): _wr(32, a, v)
def set8(a, b):  w8(a,  _rd(8, a) | b)
def clr8(a, b):  w8(a,  _rd(8, a) & ~b)
def set32(a, b): w32(a, _rd(32, a) | b)
def clr32(a, b): w32(a, _rd(32, a) & ~b)

def chipc(field):
    return int(re.search(r"\.%s\s*=\s*(\d+)\s*," % field, open(root + "/rtw8821c.c", encoding="utf-8").read()).group(1))

R = cv
# txdma_queue_mapping (PCIe: rqpn_table[1] = vo, vi, be, bk, mg, hi)
_c = open(root + "/rtw8821c.c", encoding="utf-8").read()
_dma = {n: int(v) for n, v in re.findall(r"(RTW_DMA_MAPPING_\w+)\s*=\s*(\d+)", open(root + "/main.h", encoding="utf-8").read())}
def _row(name, idx):
    m = re.search(r"static const struct \w+ %s\[\] = \{\n(.*?)\n\};" % name, _c, re.S)
    b = re.sub(r"/\*.*?\*/", "", m.group(1), flags=re.S)
    return [x.strip() for x in re.findall(r"\{([^{}]*)\}", b)[idx].replace("\n", " ").split(",") if x.strip()]
_pg = [int(x) for x in _row("page_table_8821c", 1)]            # hq, nq, lq, exq, gapq
_rq = [_dma[x] for x in _row("rqpn_table_8821c", 1)]           # vo, vi, be, bk, mg, hi
hq, nq, lq, exq, gapq = _pg
vo, vi, be, bk, mg, hi = _rq

pq = (R("BIT_TXDMA_HIQ_MAP(%d)" % hi) | R("BIT_TXDMA_MGQ_MAP(%d)" % mg) | R("BIT_TXDMA_BKQ_MAP(%d)" % bk) |
      R("BIT_TXDMA_BEQ_MAP(%d)" % be) | R("BIT_TXDMA_VIQ_MAP(%d)" % vi) | R("BIT_TXDMA_VOQ_MAP(%d)" % vo))
w16(R("REG_TXDMA_PQ_MAP"), pq)
w8(R("REG_CR"), 0)
w8(R("REG_CR"), R("MAC_TRX_ENABLE"))
w32(R("REG_H2CQ_CSR"), R("BIT_H2CQ_FULL"))
EV_AFTER_TXDMA = len(_ev)

# rtw_set_trx_fifo_info (3081) + priority_queue_cfg
page = R("TX_PAGE_SIZE")
txff_pg = chipc("txff_size") // page
rsvd = (chipc("rsvd_drv_pg_num") + R("RSVD_PG_H2C_EXTRAINFO_NUM") + R("RSVD_PG_H2C_STATICINFO_NUM") +
        R("RSVD_PG_H2CQ_NUM") + R("RSVD_PG_CPU_INSTRUCTION_NUM") + R("RSVD_PG_FW_TXBUF_NUM") + chipc("csi_buf_pg_num"))
acq = txff_pg - rsvd
boundary = txff_pg - rsvd
cur = txff_pg - chipc("csi_buf_pg_num")
cur -= R("RSVD_PG_FW_TXBUF_NUM"); cur -= R("RSVD_PG_CPU_INSTRUCTION_NUM")
cur -= R("RSVD_PG_H2CQ_NUM"); h2cq_pg = cur
cur -= R("RSVD_PG_H2C_STATICINFO_NUM"); cur -= R("RSVD_PG_H2C_EXTRAINFO_NUM"); cur -= chipc("rsvd_drv_pg_num")
assert cur == boundary
pubq = acq - hq - lq - nq - exq - gapq

w16(R("REG_FIFOPAGE_INFO_1"), hq); w16(R("REG_FIFOPAGE_INFO_2"), lq); w16(R("REG_FIFOPAGE_INFO_3"), nq)
w16(R("REG_FIFOPAGE_INFO_4"), exq); w16(R("REG_FIFOPAGE_INFO_5"), pubq)
set32(R("REG_RQPN_CTRL_2"), R("BIT_LD_RQPN"))
w16(R("REG_FIFOPAGE_CTRL_2"), boundary)
set8(R("REG_FWHW_TXQ_CTRL") + 2, R("BIT_EN_WR_FREE_TAIL") >> 16)
w16(R("REG_BCNQ_BDNY_V1"), boundary)
w16(R("REG_FIFOPAGE_CTRL_2") + 2, boundary)
w16(R("REG_BCNQ1_BDNY_V1"), boundary)
w32(R("REG_RXFF_BNDY"), chipc("rxff_size") - R("C2H_PKT_BUF") - 1)
set8(LLT, R("BIT_AUTO_INIT_LLT_V1"))
EV_AFTER_LLT = len(_ev)            # после записи, ждущей самоочистки AUTO_LLT
w8(R("REG_CR") + 3, 0)

# init_h2c (3081)
h2c_addr = h2cq_pg << R("TX_PAGE_SIZE_SHIFT")
h2c_size = R("RSVD_PG_H2CQ_NUM") << R("TX_PAGE_SIZE_SHIFT")
for reg, tail in (("REG_H2C_HEAD", 0), ("REG_H2C_READ_ADDR", 0), ("REG_H2C_TAIL", 1)):
    a = R(reg); v = _rd(32, a) & 0xFFFC0000
    w32(a, v | (h2c_addr + (h2c_size if tail else 0)))
a = R("REG_H2C_INFO"); w8(a, (_rd(8, a) & 0xFC) | 0x01)
a = R("REG_H2C_INFO"); w8(a, (_rd(8, a) & 0xFB) | 0x04)
a = R("REG_TXDMA_OFFSET_CHK") + 1; w8(a, (_rd(8, a) & 0x7F) | 0x80)
EV_AFTER_H2C = len(_ev)

# rtw8821c_mac_init
w8(R("REG_AMPDU_MAX_TIME_V1"), R("WLAN_AMPDU_MAX_TIME"))
set8(R("REG_TX_HANG_CTRL"), R("BIT_EN_EOF_V1"))
pre = R("WLAN_PRE_TXCNT_TIME_TH") | R("BIT_EN_PRECNT")
w8(R("REG_PRECNT_CTRL"), pre & 0xFF); w8(R("REG_PRECNT_CTRL") + 1, pre >> 8)
w32(R("REG_PROT_MODE_CTRL"), R("WLAN_RTS_LEN_TH") | (R("WLAN_RTS_TX_TIME_TH") << 8) |
    (R("WLAN_MAX_AGG_PKT_LIMIT") << 16) | (R("WLAN_RTS_MAX_AGG_PKT_LIMIT") << 24))
w16(R("REG_BAR_MODE_CTRL") + 2, R("WLAN_BAR_RETRY_LIMIT") | (R("WLAN_RA_TRY_RATE_AGG_LIMIT") << 8))
w8(R("REG_FAST_EDCA_VOVI_SETTING"), R("FAST_EDCA_VO_TH")); w8(R("REG_FAST_EDCA_VOVI_SETTING") + 2, R("FAST_EDCA_VI_TH"))
w8(R("REG_FAST_EDCA_BEBK_SETTING"), R("FAST_EDCA_BE_TH")); w8(R("REG_FAST_EDCA_BEBK_SETTING") + 2, R("FAST_EDCA_BK_TH"))
set8(R("REG_INIRTS_RATE_SEL"), 1 << 5)
clr8(R("REG_TIMER0_SRC_SEL"), R("BIT_TSFT_SEL_TIMER0"))
w16(R("REG_TXPAUSE"), 0)
w8(R("REG_SLOT"), R("WLAN_SLOT_TIME")); w8(R("REG_PIFS"), R("WLAN_PIFS_TIME")); w32(R("REG_SIFS"), R("WLAN_SIFS_CFG"))
w16(R("REG_EDCA_VO_PARAM") + 2, R("WLAN_VO_TXOP_LIMIT")); w16(R("REG_EDCA_VI_PARAM") + 2, R("WLAN_VI_TXOP_LIMIT"))
w32(R("REG_RD_NAV_NXT"), R("WLAN_NAV_CFG")); w16(R("REG_RXTSF_OFFSET_CCK"), R("WLAN_RX_TSF_CFG"))
set8(R("REG_BCN_CTRL"), R("BIT_EN_BCN_FUNCTION"))
w32(R("REG_TBTT_PROHIBIT"), R("WLAN_TBTT_TIME")); w8(R("REG_DRVERLYINT"), R("WLAN_DRV_EARLY_INT"))
w8(R("REG_BCNDMATIM"), R("WLAN_BCN_DMA_TIME"))
clr8(R("REG_TX_PTCL_CTRL") + 1, R("BIT_SIFS_BK_EN") >> 8)
w16(R("REG_RXFLTMAP0"), R("WLAN_RX_FILTER0")); w16(R("REG_RXFLTMAP1"), R("WLAN_RX_FILTER1"))
w16(R("REG_RXFLTMAP2"), R("WLAN_RX_FILTER2")); w32(R("REG_RCR"), R("WLAN_RCR_CFG"))
w8(R("REG_RX_PKT_LIMIT"), R("WLAN_RXPKT_MAX_SZ_512"))
w8(R("REG_TCR") + 2, R("WLAN_TX_FUNC_CFG2")); w8(R("REG_TCR") + 1, R("WLAN_TX_FUNC_CFG1"))
w8(R("REG_ACKTO_CCK"), 0x40)
set8(R("REG_WMAC_TRXPTCL_CTL_H"), 1 << 1)
set8(R("REG_SND_PTCL_CTRL"), R("BIT_DIS_CHK_VHTSIGB_CRC"))
w32(R("REG_WMAC_OPTION_FUNCTION") + 8, R("WLAN_MAC_OPT_FUNC2"))
w8(R("REG_WMAC_OPTION_FUNCTION") + 4, R("WLAN_MAC_OPT_NORM_FUNC1"))
EV_AFTER_CHIP = len(_ev)

# rtw_drv_info_cfg (3081)
w8(R("REG_RX_DRVINFO_SZ"), R("PHY_STATUS_SIZE"))
a = R("REG_TRXFF_BNDY") + 1; w8(a, (_rd(8, a) & 0xF0) | 0xF)
set32(R("REG_RCR"), R("BIT_APP_PHYSTS"))
clr32(R("REG_WMAC_OPTION_FUNCTION") + 4, (1 << 8) | (1 << 9))

out.append("\n/* rtw_mac_init(): ожидаемые записи (ширина в битах, смещение, значение) по порядку. */\n")
out.append("static const struct { unsigned w; uint32_t a, v; } mac_init_writes[] = {\n")
for w_, a_, v_ in _ev:
    out.append("    { %d, 0x%04X, 0x%X },\n" % (w_, a_, v_))
out.append("};\n")
out.append("#define V_MAC_EV_AFTER_TXDMA %d\n#define V_MAC_EV_AFTER_LLT %d\n#define V_MAC_EV_AFTER_H2C %d\n#define V_MAC_EV_AFTER_CHIP %d\n"
           % (EV_AFTER_TXDMA, EV_AFTER_LLT, EV_AFTER_H2C, EV_AFTER_CHIP))
out.append("#define V_MAC_RSVD_BOUNDARY %d\n#define V_MAC_PUBQ_PAGES %d\n#define V_MAC_H2CQ_PAGE %d\n"
           % (boundary, pubq, h2cq_pg))
for n_ in ("REG_AUTO_LLT_V1", "REG_H2C_PKT_WRITEADDR", "REG_H2C_PKT_READADDR", "REG_CR", "REG_RCR", "REG_TXDMA_PQ_MAP"):
    out.append("#define V_%s 0x%Xu\n" % (n_, R(n_)))
out.append("#define V_MAC_CR_FINAL 0x%Xu\n#define V_MAC_PQMAP_FINAL 0x%Xu\n#define V_MAC_RCR_FINAL 0x%Xu\n"
           % (_rd(16, R("REG_CR")), _rd(16, R("REG_TXDMA_PQ_MAP")), _rd(32, R("REG_RCR"))))
print("mac_init: записей %d, граница %d, pubq %d, h2cq стр. %d" % (len(_ev), boundary, pubq, h2cq_pg))
# ---------------------------------------------------------------------------
# Приём (RX): позиции полей RX-дескриптора и PHY-статуса, параметры кольца, таблицы LNA.
# Разбираются заново из rx.h / rtw8821c.h / pci.h / main.h (независимо от драйвера и его .inc).
_rxh = open(root + "/rx.h", encoding="utf-8").read()
_h88 = open(root + "/rtw8821c.h", encoding="utf-8").read()
_pci = open(root + "/pci.h", encoding="utf-8").read()
_main = open(root + "/main.h", encoding="utf-8").read()

def _lohi(expr):
    m = re.fullmatch(r"GENMASK\((\d+),\s*(\d+)\)", expr.strip())
    if m:
        return int(m.group(2)), int(m.group(1))
    m = re.fullmatch(r"BIT\((\d+)\)", expr.strip())
    assert m, expr
    return int(m.group(1)), int(m.group(1))

out.append("\n/* ---- приём: поля RX-дескриптора (слово определяется именем Wn) ---- */\n")
for m in re.finditer(r"^#define\s+RTW_RX_DESC_(W\d_\w+)\s+((?:GENMASK|BIT)\([^)]*\))", _rxh, re.M):
    lo, hi = _lohi(m.group(2))
    out.append("#define V_RXD_%s_LO %d\n#define V_RXD_%s_HI %d\n" % (m.group(1), lo, m.group(1), hi))
for name in ("P0_VGA", "P0_LNA_L", "P0_LNA_H", "P1_PWDB_A", "P1_RF_MODE", "P1_L_RXSC", "P1_HT_RXSC"):
    m = re.search(r"#define\s+GET_PHY_STAT_%s\(phy_stat\)\s*\\\s*le32_get_bits\(\*\(\(__le32 \*\)\(phy_stat\) \+ (0x[0-9A-Fa-f]+|\d+)\),\s*((?:GENMASK|BIT)\([^)]*\))\)" % name, _h88)
    lo, hi = _lohi(m.group(2))
    out.append("#define V_PHY_%s_W %d\n#define V_PHY_%s_LO %d\n#define V_PHY_%s_HI %d\n" % (name, int(m.group(1), 0), name, lo, name, hi))
_hw = re.search(r"^#define\s+TRX_BD_HW_IDX_MASK\s+(GENMASK\([^)]*\))", _pci, re.M)
lo, hi = _lohi(_hw.group(1))
out.append("#define V_RX_HW_IDX_LO %d\n#define V_RX_HW_IDX_HI %d\n" % (lo, hi))
out.append("#define V_RTK_PCI_RXBD_IDX_MPDUQ 0x%Xu\n" % int(re.search(r"^#define\s+RTK_PCI_RXBD_IDX_MPDUQ\s+(0x[0-9A-Fa-f]+)", _pci, re.M).group(1), 16))
out.append("#define V_RX_TAG_MAX %s\n" % re.search(r"^#define\s+RX_TAG_MAX\s+(\d+)", _pci, re.M).group(1))
out.append("#define V_RX_BUF_SIZE %d\n" % cv(re.search(r"^#define\s+RTK_PCI_RX_BUF_SIZE\s+(\([^)]*\))", _pci, re.M).group(1)))
out.append("#define V_RX_PKT_DESC_SZ %s\n" % re.search(r"\.rx_pkt_desc_sz\s*=\s*(\d+)", _c).group(1))
out.append("#define V_PHY_STATUS_SIZE %d\n" % cv("PHY_STATUS_SIZE"))
_em = re.search(r"enum rtw_trx_desc_rate \{(.*?)\n\};", _main, re.S).group(1)
_cur, _rates = -1, {}
for _n, _v in re.findall(r"^\s*(DESC_\w+)\s*(?:=\s*(0x[0-9A-Fa-f]+|\d+))?\s*,", _em, re.M):
    _cur = int(_v, 0) if _v else _cur + 1
    _rates[_n] = _cur
for _n in ("DESC_RATE1M", "DESC_RATE6M", "DESC_RATE11M", "DESC_RATEMCS0", "DESC_RATE_MAX"):
    out.append("#define V_%s %d\n" % (_n, _rates[_n]))
for i_ in (0, 1):
    m = re.search(r"static const s8 lna_gain_table_%d\[\d+\] = \{(.*?)\};" % i_, _c, re.S)
    vals = [int(x) for x in re.findall(r"-?\d+", m.group(1))]
    out.append("static const int V_lna_gain_%d[%d] = { %s };\n" % (i_, len(vals), ", ".join(map(str, vals))))
# ---------------------------------------------------------------------------
# Эталон выбора канала (rtw8821c_set_channel, 20 МГц): модель, написанная ОТДЕЛЬНО от драйвера.
# Радио имитируется так: запись по SIPI (0xC90) меняет значение в прямом окне чтения 0x2800 + 4*адрес.
_c88 = open(root + "/rtw8821c.c", encoding="utf-8").read()
_swing = [int(x, 0) for x in re.search(r"u32 swing2setting\[4\] = \{(.*?)\};", _c88).group(1).split(",")]
_btg = [int(x, 16) for x in re.findall(r"case (0x[0-9a-fA-F]+):",
        re.search(r"switch \(efuse->rfe_option\) \{(.*?)hal->rfe_btg = true;", _c88, re.S).group(1))]
RF_BASE = int(re.search(r"\.rf_base_addr\s*=\s*\{(0x[0-9A-Fa-f]+)", _c88).group(1), 16)
CH_PARAM = (0x11223344, 0x55667788, 0x99AABBCC)
RF_INIT = ((0x18, 0xFFFFF), (0xDF, 0xA5A5A), (0x64, 0x12345), (0xB8, 0x5C321))

def channel_model(channel, rfe_option, swing2g, swing5g):
    mem, ev = {}, []
    def rd(w, a):
        return sum(mem.get(a + i, 0) << (8 * i) for i in range(w // 8))
    def wr(w, a, v):
        v &= (1 << w) - 1
        ev.append((w, a, v))
        for i in range(w // 8):
            mem[a + i] = (v >> (8 * i)) & 0xFF
    def ctz(m): return (m & -m).bit_length() - 1
    def w32m(a, m, d): wr(32, a, (rd(32, a) & ~m) | ((d << ctz(m)) & m))
    def rf_read(addr): return rd(32, RF_BASE + 4 * addr) & 0xFFFFF
    def rf_write(addr, data):
        wr(32, 0xC90, ((((addr & 0xFF) << 20) | (data & 0xFFFFF)) & 0x0FFFFFFF))
        ev.append((0, 0, 13))
        for i in range(4):                                  # имитация: радио приняло значение
            mem[RF_BASE + 4 * addr + i] = ((data & 0xFFFFF) >> (8 * i)) & 0xFF
    def write_rf(addr, mask, data):
        if mask != 0xFFFFF:
            data = (rf_read(addr) & ~mask) | (data << ctz(mask))
        rf_write(addr, data)
    for a_, v_ in RF_INIT:                                  # начальные значения радио — ненулевые
        for i in range(4):
            mem[RF_BASE + 4 * a_ + i] = (v_ >> (8 * i)) & 0xFF
    R = cv
    bit = lambda n: 1 << n
    # set_channel_bb
    if channel <= 14:
        w32m(R("REG_RXPSEL"), bit(28), 1); w32m(R("REG_CCK_CHECK"), bit(7), 0)
        w32m(R("REG_ENTXCCK"), bit(18), 0); w32m(R("REG_RXCCAMSK"), 0x0000FC00, 15)
        w32m(R("REG_TXSCALE_A"), 0xF00, 0); w32m(R("REG_CLKTRK"), 0x1FFE0000, 0x96A)
        if channel == 14:
            w32m(R("REG_TXSF2"), R("MASKDWORD"), 0xB81C); w32m(R("REG_TXSF6"), R("MASKLWORD"), 0)
            w32m(R("REG_TXFILTER"), R("MASKDWORD"), 0x3667)
        else:
            w32m(R("REG_TXSF2"), R("MASKDWORD"), CH_PARAM[0]); w32m(R("REG_TXSF6"), R("MASKLWORD"), CH_PARAM[1] & 0xFFFF)
            w32m(R("REG_TXFILTER"), R("MASKDWORD"), CH_PARAM[2])
    elif channel > 35:
        w32m(R("REG_ENTXCCK"), bit(18), 1); w32m(R("REG_CCK_CHECK"), bit(7), 1)
        w32m(R("REG_RXPSEL"), bit(28), 0); w32m(R("REG_RXCCAMSK"), 0x0000FC00, 15)
        if 36 <= channel <= 64: w32m(R("REG_TXSCALE_A"), 0xF00, 1)
        elif 100 <= channel <= 144: w32m(R("REG_TXSCALE_A"), 0xF00, 2)
        elif channel >= 149: w32m(R("REG_TXSCALE_A"), 0xF00, 3)
        for lo, hi, v in ((36, 48, 0x494), (52, 64, 0x453), (100, 116, 0x452), (118, 177, 0x412)):
            if lo <= channel <= hi:
                w32m(R("REG_CLKTRK"), 0x1FFE0000, v); break
    v = (rd(32, R("REG_ADCCLK")) & 0xFFCFFC00) | 0x10010000
    w32m(R("REG_ADCCLK"), R("MASKDWORD"), v); w32m(R("REG_ADC160"), bit(30), 1)
    # bb_swing
    setting = swing2g if channel <= 14 else swing5g
    if setting > 9: setting = 0
    w32m(R("REG_TXSCALE_A"), 0xFFE00000, _swing[setting // 3])
    # set_channel_mac
    wr(8, R("REG_DATA_SC"), R("BIT_TXSC_20M(0)") | R("BIT_TXSC_40M(0)"))
    wr(32, R("REG_WMAC_TRXPTCL_CTL"), rd(32, R("REG_WMAC_TRXPTCL_CTL")) & ~R("BIT_RFMOD"))
    v = rd(32, R("REG_AFE_CTRL1")) & ~R("BIT_MAC_CLK_SEL")
    wr(32, R("REG_AFE_CTRL1"), v | (R("MAC_CLK_HW_DEF_80M") << R("BIT_SHIFT_MAC_CLK_SEL")))
    wr(8, R("REG_USTIME_TSF"), R("MAC_CLK_SPEED")); wr(8, R("REG_USTIME_EDCA"), R("MAC_CLK_SPEED"))
    v = rd(8, R("REG_CCK_CHECK")) & ~R("BIT_CHECK_CCK_EN")
    if channel > 35: v |= R("BIT_CHECK_CCK_EN")
    wr(8, R("REG_CCK_CHECK"), v)
    # set_channel_rf
    rf18 = rf_read(0x18) & ~(R("RF18_BAND_MASK") | R("RF18_CHANNEL_MASK") | R("RF18_RFSI_MASK") | R("RF18_BW_MASK"))
    rf18 |= R("RF18_BAND_2G") if channel <= 14 else R("RF18_BAND_5G")
    rf18 |= channel & R("RF18_CHANNEL_MASK")
    if 100 <= channel <= 140: rf18 |= R("RF18_RFSI_GE")
    elif channel > 140: rf18 |= R("RF18_RFSI_GT")
    rf18 |= R("RF18_BW_20M")

    def switch_rf_set(kind):
        wr(32, R("REG_DMEM_CTRL"), rd(32, R("REG_DMEM_CTRL")) | R("BIT_WL_RST"))
        wr(32, R("REG_SYS_CTRL"), rd(32, R("REG_SYS_CTRL")) | R("BIT_FEN_EN"))
        reg = rd(32, R("REG_RFECTL"))
        if kind == "btg":
            reg |= R("B_BTG_SWITCH")
            reg &= ~(R("B_CTRL_SWITCH") | R("B_WL_SWITCH") | R("B_WLG_SWITCH") | R("B_WLA_SWITCH"))
            w32m(R("REG_ENRXCCA"), R("MASKBYTE2"), R("BTG_CCA")); w32m(R("REG_ENTXCCK"), R("MASKLWORD"), R("BTG_LNA"))
        elif kind == "wlg":
            reg |= R("B_WL_SWITCH") | R("B_WLG_SWITCH")
            reg &= ~(R("B_BTG_SWITCH") | R("B_CTRL_SWITCH") | R("B_WLA_SWITCH"))
            w32m(R("REG_ENRXCCA"), R("MASKBYTE2"), R("WLG_CCA")); w32m(R("REG_ENTXCCK"), R("MASKLWORD"), R("WLG_LNA"))
        else:
            reg |= R("B_WL_SWITCH") | R("B_WLA_SWITCH")
            reg &= ~(R("B_BTG_SWITCH") | R("B_CTRL_SWITCH") | R("B_WLG_SWITCH"))
        wr(32, R("REG_RFECTL"), reg)

    lut = R("RF_LUTDBG"); xtal = R("RF_XTALX2")
    if channel <= 14:
        switch_rf_set("btg" if rfe_option in _btg else "wlg")
        write_rf(lut, bit(6), 1); write_rf(0x64, 0xF, 0xF)
    else:
        switch_rf_set("wla")
        write_rf(lut, bit(6), 0)
    write_rf(0x18, 0xFFFFF, rf18)
    write_rf(xtal, bit(19), 0); write_rf(xtal, bit(19), 1)
    # set_channel_rxdfir
    w32m(R("REG_ACBB0"), bit(29) | bit(28), 2); w32m(R("REG_ACBBRXFIR"), bit(29) | bit(28), 2)
    w32m(R("REG_TXDFIR"), bit(31), 1); w32m(R("REG_CHFIR"), bit(31), 0)
    return ev, rf_read(0x18)

def _fnv(ev):
    h = 2166136261
    for t in ev:
        for x in t:
            for i in range(4):
                h = ((h ^ ((x >> (8 * i)) & 0xFF)) * 16777619) & 0xFFFFFFFF
    return h

# (канал, RFE-опция, swing 2,4 ГГц, swing 5 ГГц)
CHAN_CASES = [(1, 0x02, 0, 0), (6, 0x02, 3, 0), (11, 0x00, 9, 0), (13, 0x00, 12, 0), (14, 0x02, 6, 0),
              (36, 0x02, 0, 3), (48, 0x00, 0, 9), (52, 0x00, 0, 6), (64, 0x04, 0, 0), (100, 0x04, 0, 1),
              (116, 0x07, 0, 3), (140, 0x02, 0, 0), (144, 0x02, 0, 10), (149, 0x0F, 0, 5), (165, 0x00, 0, 0),
              (177, 0x0C, 0, 8)]
out.append("\n/* выбор канала: канал, RFE, swing, число событий, хэш последовательности, RF18 после */\n")
out.append("static const struct { unsigned ch, rfe, sw2g, sw5g, events; uint32_t hash, rf18; } chan_vectors[] = {\n")
for c_, r_, s2, s5 in CHAN_CASES:
    ev_, rf18_ = channel_model(c_, r_, s2, s5)
    out.append("    { %d, 0x%02X, %d, %d, %d, 0x%08Xu, 0x%05Xu },\n" % (c_, r_, s2, s5, len(ev_), _fnv(ev_), rf18_))
out.append("};\n")
for n_, v_ in zip(("V_CH_PARAM0", "V_CH_PARAM1", "V_CH_PARAM2"), CH_PARAM):
    out.append("#define %s 0x%08Xu\n" % (n_, v_))
out.append("#define V_RF_BASE_A 0x%Xu\n" % RF_BASE)
out.append("static const struct { unsigned addr; uint32_t val; } rf_init[] = {\n")
for a_, v_ in RF_INIT:
    out.append("    { 0x%02X, 0x%05Xu },\n" % (a_, v_))
out.append("};\n")
open("tools/rtw8821c_hw_vectors.inc", "w", encoding="utf-8").write("".join(out))
print("записей питания:", len(writes), " опросов:", len(polls))
for p in polls: print("  опрос после", p[0], "записей:", "0x%04X mask 0x%02X == 0x%02X" % p[1:])
