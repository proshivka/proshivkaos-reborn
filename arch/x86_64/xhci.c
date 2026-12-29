/* arch/x86_64/xhci.c — драйвер контроллеров xHCI (polling) для x86_64.
 *
 * Возможности:
 *   - перебор всех контроллеров xHCI на PCI (до XHCI_MAX_CTRLS);
 *   - BIOS/UEFI ownership handoff (USBLEGSUP);
 *   - калиброванные миллисекундные паузы через hal_time_ms();
 *   - рекурсивное перечисление USB 2.0 и USB 3.0 хабов (глубина до 5);
 *   - обновление EP0 MaxPacketSize через Evaluate Context (для FS-устройств);
 *   - поддержка составных (composite) USB HID Boot устройств (клавиатура + мышь).
 */
#include <stddef.h>
#include <stdint.h>

#include "xhci.h"
#include "pci.h"
#include "hal_time.h"

void          serial_write(const char *s);
uint64_t      x86_64_virt_to_phys(const void *v);
volatile void *x86_64_map_mmio(uint64_t phys, size_t size);

/* ---- Регистры xHCI ----------------------------------------------------- */
#define XHCI_CAP_CAPLENGTH   0x00
#define XHCI_CAP_HCSPARAMS1  0x04
#define XHCI_CAP_HCSPARAMS2  0x08
#define XHCI_CAP_HCCPARAMS1  0x10
#define XHCI_CAP_DBOFF       0x14
#define XHCI_CAP_RTSOFF      0x18

#define XHCI_OP_USBCMD       0x00
#define XHCI_OP_USBSTS       0x04
#define XHCI_OP_CRCR         0x18
#define XHCI_OP_DCBAAP       0x30
#define XHCI_OP_CONFIG       0x38
#define XHCI_OP_PORTSC_BASE  0x400

#define USBCMD_RS            (1u << 0)
#define USBCMD_HCRST         (1u << 1)

#define USBSTS_HCH           (1u << 0)
#define USBSTS_CNR           (1u << 11)

#define PORTSC_CCS           (1u << 0)
#define PORTSC_PED           (1u << 1)
#define PORTSC_PR            (1u << 4)
#define PORTSC_CSC           (1u << 17)
#define PORTSC_PRC           (1u << 21)
#define PORTSC_CHANGE_BITS   0x00FE0000u
/* PED тоже RW1C: запись 1 ВЫКЛЮЧАЕТ порт, поэтому при read-modify-write
 * этот бит, как и биты изменений, всегда пишется нулём. */
#define PORTSC_RW1C_BITS     (PORTSC_CHANGE_BITS | PORTSC_PED)

/* ---- TRB типы ---------------------------------------------------------- */
#define TRB_TYPE_NORMAL        1
#define TRB_TYPE_SETUP         2
#define TRB_TYPE_DATA          3
#define TRB_TYPE_STATUS        4
#define TRB_TYPE_LINK          6
#define TRB_TYPE_ENABLE_SLOT   9
#define TRB_TYPE_DISABLE_SLOT  10
#define TRB_TYPE_ADDR_DEV      11
#define TRB_TYPE_CONF_EP       12
#define TRB_TYPE_EVAL_CTX      13
#define TRB_TYPE_TRANSFER_EV   32
#define TRB_TYPE_CMD_COMP_EV   33

#define TRB_CYCLE              (1u << 0)
#define TRB_TC                 (1u << 1)
#define TRB_IOC                (1u << 5)
#define TRB_IDT                (1u << 6)
#define TRB_DIR_IN             (1u << 16)

/* ---- USB Hub стандартные константы ------------------------------------- */
#define USB_HUB_FEAT_PORT_RESET      4
#define USB_HUB_FEAT_PORT_POWER      8
#define USB_HUB_FEAT_C_PORT_CONN     16
#define USB_HUB_FEAT_C_PORT_RESET    20

#define USB_HUB_PS_CONNECTION        0x0001u
#define USB_HUB_PS_ENABLE            0x0002u
#define USB_HUB_PS_RESET             0x0010u
#define USB_HUB_PS_LOW_SPEED         0x0200u
#define USB_HUB_PS_HIGH_SPEED        0x0400u
#define USB_HUB_PC_RESET             0x0010u

typedef struct {
    uint64_t param;
    uint32_t status;
    uint32_t control;
} __attribute__((packed)) xhci_trb_t;

typedef struct {
    uint64_t ring_base;
    uint32_t ring_size;
    uint32_t rsvd;
} __attribute__((packed)) xhci_erst_entry_t;

#define XHCI_MAX_CTRLS  4
#define MAX_SLOTS       16
#define CMD_RING_SIZE   64
#define EVT_RING_SIZE   64
#define XFER_RING_SIZE  32
#define MAX_HUB_DEPTH   5
#define ROOT_SCAN_MS    250u
#define HUB_SCAN_MS     500u

/* Занятый слот. Место в дереве USB задаётся тройкой root_port/route/depth. */
typedef struct {
    uint8_t  used;
    uint8_t  root_port;
    uint8_t  depth;
    uint8_t  speed;
    uint8_t  tt_slot, tt_port;
    uint8_t  hub_ports;      /* 0 — не хаб */
    uint32_t route;
} usb_dev_t;

typedef struct {
    int               index;
    int               ready;
    volatile uint8_t *cap;
    volatile uint8_t *op;
    volatile uint8_t *rt;
    volatile uint8_t *db;

    uint8_t  max_slots;
    uint8_t  max_ports;
    uint8_t  csz;

    uint32_t cmd_idx;
    uint32_t cmd_cycle;
    uint32_t evt_idx;
    uint32_t evt_cycle;

    uint32_t ep0_idx[MAX_SLOTS + 1];
    uint32_t ep0_cycle[MAX_SLOTS + 1];

    usb_dev_t devs[MAX_SLOTS + 1];

    uint64_t          dcbaa[MAX_SLOTS + 1]             __attribute__((aligned(64)));
    xhci_trb_t        cmd_ring[CMD_RING_SIZE]          __attribute__((aligned(64)));
    xhci_trb_t        evt_ring[EVT_RING_SIZE]          __attribute__((aligned(64)));
    xhci_erst_entry_t erst[1]                          __attribute__((aligned(64)));
    uint8_t           dev_ctx[MAX_SLOTS + 1][32 * 64]  __attribute__((aligned(64)));
    xhci_trb_t        ep0_ring[MAX_SLOTS + 1][XFER_RING_SIZE] __attribute__((aligned(64)));
} xhci_ctrl_t;

typedef struct {
    uint8_t  used;
    uint8_t  active;
    uint8_t  ctrl_idx;
    uint8_t  slot;
    uint8_t  dci;
    uint16_t max_pkt;
    uint32_t idx;
    uint32_t cycle;
} intr_ep_state_t;

static xhci_ctrl_t     g_ctrls[XHCI_MAX_CTRLS] __attribute__((aligned(64)));
static int             g_ctrl_count = 0;

/* Общие буферы для синхронной инициализации устройств */
static uint8_t         g_input_ctx[33 * 64] __attribute__((aligned(64)));
static uint8_t         g_ctrl_buf[256]      __attribute__((aligned(64)));
static uint8_t         g_report_desc[1024]  __attribute__((aligned(1024)));

/* Пул Interrupt IN endpoint'ов (HID) поверх всех контроллеров */
static intr_ep_state_t g_intr[XHCI_MAX_HID_DEVS];
static xhci_trb_t      g_intr_ring[XHCI_MAX_HID_DEVS][XFER_RING_SIZE] __attribute__((aligned(64)));
static uint8_t         g_hid_buf[XHCI_MAX_HID_DEVS][64]               __attribute__((aligned(64)));
static int             g_intr_count = 0;

/* Scratchpad-буферы: рабочая память, которую требуют многие реальные
 * контроллеры (HCSPARAMS2). Общий пул на все контроллеры, 2 МиБ. */
#define XHCI_SCRATCH_PAGES 512u
static uint8_t  g_scratch[XHCI_SCRATCH_PAGES][4096] __attribute__((aligned(4096)));
static uint64_t g_scratch_ptrs[XHCI_SCRATCH_PAGES]  __attribute__((aligned(4096)));
static uint32_t g_scratch_used = 0;

/* ---- Утилиты ----------------------------------------------------------- */
static void zero_mem(void *p, size_t n) {
    uint8_t *b = (uint8_t *)p;
    for (size_t i = 0; i < n; i++) b[i] = 0;
}

static void delay_ms(uint32_t ms) {
    if (ms == 0) return;
    uint64_t start = hal_time_ms();
    uint64_t target = start + ms;
    /* Страховка, если TSC/PIT не откалибровался на нестандартном железе */
    uint64_t guard = (uint64_t)ms * 2000000ULL;
    while (hal_time_ms() < target && guard-- > 0)
        __asm__ volatile ("pause");
}

static inline uint32_t mmio_r32(volatile uint8_t *base, uint32_t off) {
    return *(volatile uint32_t *)(base + off);
}
static inline void mmio_w32(volatile uint8_t *base, uint32_t off, uint32_t v) {
    *(volatile uint32_t *)(base + off) = v;
}
static inline void mmio_w64(volatile uint8_t *base, uint32_t off, uint64_t v) {
    *(volatile uint32_t *)(base + off)     = (uint32_t)(v & 0xFFFFFFFFu);
    *(volatile uint32_t *)(base + off + 4) = (uint32_t)(v >> 32);
}

static void ring_doorbell(xhci_ctrl_t *c, uint8_t slot, uint32_t target) {
    mmio_w32(c->db, (uint32_t)slot * 4u, target);
}

static void *ctx_ptr(const xhci_ctrl_t *c, uint8_t *base, int index) {
    return base + (size_t)index * (c->csz ? 64u : 32u);
}

/* ---- Command Ring / Event Ring ----------------------------------------- */
static void cmd_ring_push(xhci_ctrl_t *c, uint64_t param, uint32_t status, uint32_t control) {
    xhci_trb_t *trb = &c->cmd_ring[c->cmd_idx];
    trb->param   = param;
    trb->status  = status;
    trb->control = (control & ~TRB_CYCLE) | c->cmd_cycle;

    c->cmd_idx++;
    if (c->cmd_idx == CMD_RING_SIZE - 1) {
        xhci_trb_t *link = &c->cmd_ring[c->cmd_idx];
        link->param   = x86_64_virt_to_phys(&c->cmd_ring[0]);
        link->status  = 0;
        link->control = (TRB_TYPE_LINK << 10) | TRB_TC | c->cmd_cycle;
        c->cmd_idx = 0;
        c->cmd_cycle ^= 1;
    }
    ring_doorbell(c, 0, 0);
}

static void intr_arm(int hid_id) {
    if (hid_id < 0 || hid_id >= g_intr_count) return;
    intr_ep_state_t *st = &g_intr[hid_id];
    if (!st->active) return;

    xhci_ctrl_t *c = &g_ctrls[st->ctrl_idx];
    xhci_trb_t *trb = &g_intr_ring[hid_id][st->idx];
    trb->param   = x86_64_virt_to_phys(g_hid_buf[hid_id]);
    trb->status  = (uint32_t)st->max_pkt;
    trb->control = ((uint32_t)TRB_TYPE_NORMAL << 10) | TRB_IOC | st->cycle;

    st->idx++;
    if (st->idx == XFER_RING_SIZE - 1) {
        xhci_trb_t *link = &g_intr_ring[hid_id][st->idx];
        link->param   = x86_64_virt_to_phys(&g_intr_ring[hid_id][0]);
        link->status  = 0;
        link->control = (TRB_TYPE_LINK << 10) | TRB_TC | st->cycle;
        st->idx = 0;
        st->cycle ^= 1;
    }
    ring_doorbell(c, st->slot, st->dci);
}

static void handle_event(xhci_ctrl_t *c, const xhci_trb_t *ev) {
    uint32_t type = (ev->control >> 10) & 0x3F;
    if (type != TRB_TYPE_TRANSFER_EV) return;

    uint8_t slot = (uint8_t)((ev->control >> 24) & 0xFF);
    uint8_t ep   = (uint8_t)((ev->control >> 16) & 0x1F);
    uint8_t cc   = (uint8_t)((ev->status >> 24) & 0xFF);

    for (int i = 0; i < g_intr_count; i++) {
        intr_ep_state_t *st = &g_intr[i];
        if (st->active && st->ctrl_idx == c->index && st->slot == slot && st->dci == ep) {
            if (cc == 1 || cc == 13) { /* Success or Short Packet */
                uint32_t rem = ev->status & 0xFFFFFFu;
                uint16_t got = (rem <= st->max_pkt) ? (uint16_t)(st->max_pkt - rem) : 0;
                if (got > 0)
                    usb_hid_on_report(i, g_hid_buf[i], got);
            }
            intr_arm(i);
            return;
        }
    }
}

static int wait_event(xhci_ctrl_t *c, uint32_t want_type, uint8_t want_slot, xhci_trb_t *out) {
    uint64_t deadline = hal_time_ms() + 1000;
    uint64_t guard = 20000000ULL;
    while (hal_time_ms() < deadline && guard-- > 0) {
        xhci_trb_t *ev = &c->evt_ring[c->evt_idx];
        if ((ev->control & TRB_CYCLE) != c->evt_cycle) {
            __asm__ volatile ("pause");
            continue;
        }
        xhci_trb_t copy = *ev;
        c->evt_idx++;
        if (c->evt_idx == EVT_RING_SIZE) {
            c->evt_idx = 0;
            c->evt_cycle ^= 1;
        }
        uint64_t erdp = x86_64_virt_to_phys(&c->evt_ring[c->evt_idx]) | (1ULL << 3);
        mmio_w64(c->rt, 0x20 + 0x18, erdp);

        uint32_t type = (copy.control >> 10) & 0x3F;
        uint8_t  slot = (uint8_t)((copy.control >> 24) & 0xFF);
        /* Ждём завершение именно EP0 (DCI 1): на том же слоте уже может
         * прийти отчёт мыши, и его нельзя принять за ответ на запрос. */
        uint8_t  ep   = (uint8_t)((copy.control >> 16) & 0x1F);
        if (type == want_type && (want_slot == 0 || slot == want_slot) &&
            (want_type != TRB_TYPE_TRANSFER_EV || ep == 1)) {
            if (out) *out = copy;
            return 1;
        }
        handle_event(c, &copy);
    }
    return 0;
}

/* ---- Control Transfer по EP0 ------------------------------------------- */
static void ep0_push(xhci_ctrl_t *c, uint8_t slot, uint64_t param, uint32_t status, uint32_t control) {
    uint32_t idx = c->ep0_idx[slot];
    xhci_trb_t *trb = &c->ep0_ring[slot][idx];
    trb->param   = param;
    trb->status  = status;
    trb->control = (control & ~TRB_CYCLE) | c->ep0_cycle[slot];

    idx++;
    if (idx == XFER_RING_SIZE - 1) {
        xhci_trb_t *link = &c->ep0_ring[slot][idx];
        link->param   = x86_64_virt_to_phys(&c->ep0_ring[slot][0]);
        link->status  = 0;
        link->control = (TRB_TYPE_LINK << 10) | TRB_TC | c->ep0_cycle[slot];
        idx = 0;
        c->ep0_cycle[slot] ^= 1;
    }
    c->ep0_idx[slot] = idx;
}

static int control_transfer(xhci_ctrl_t *c, uint8_t slot, uint8_t bmReq, uint8_t bReq,
                            uint16_t wVal, uint16_t wIdx, uint16_t wLen, void *buf) {
    uint64_t setup_pkt = (uint64_t)bmReq
                       | ((uint64_t)bReq << 8)
                       | ((uint64_t)wVal << 16)
                       | ((uint64_t)wIdx << 32)
                       | ((uint64_t)wLen << 48);

    uint32_t trt = 0;
    if (wLen > 0)
        trt = (bmReq & 0x80) ? 3u : 2u;

    ep0_push(c, slot, setup_pkt, 8u,
             ((uint32_t)TRB_TYPE_SETUP << 10) | TRB_IDT | (trt << 16));

    if (wLen > 0 && buf) {
        uint32_t dir = (bmReq & 0x80) ? TRB_DIR_IN : 0u;
        ep0_push(c, slot, x86_64_virt_to_phys(buf), (uint32_t)wLen,
                 ((uint32_t)TRB_TYPE_DATA << 10) | dir);
    }

    uint32_t stat_dir = (wLen > 0 && (bmReq & 0x80)) ? 0u : TRB_DIR_IN;
    ep0_push(c, slot, 0, 0,
             ((uint32_t)TRB_TYPE_STATUS << 10) | stat_dir | TRB_IOC);

    ring_doorbell(c, slot, 1); /* DCI 1 = EP0 */

    xhci_trb_t ev;
    if (!wait_event(c, TRB_TYPE_TRANSFER_EV, slot, &ev))
        return 0;
    uint8_t cc = (uint8_t)((ev.status >> 24) & 0xFF);
    return (cc == 1 || cc == 13);
}

/* ---- Отключение --------------------------------------------------------- */
static void release_slot(xhci_ctrl_t *c, uint8_t slot) {
    for (int i = 0; i < g_intr_count; i++) {
        intr_ep_state_t *st = &g_intr[i];
        if (!st->used || st->ctrl_idx != c->index || st->slot != slot) continue;
        if (st->active) usb_hid_unregister_device(i);
        st->active = 0;
        st->used = 0;
    }
    cmd_ring_push(c, 0, 0, ((uint32_t)TRB_TYPE_DISABLE_SLOT << 10) |
                           ((uint32_t)slot << 24));
    xhci_trb_t ev;
    wait_event(c, TRB_TYPE_CMD_COMP_EV, 0, &ev);
    c->dcbaa[slot] = 0;
    c->devs[slot].used = 0;
}

/* Освобождает устройство в данной точке дерева и всё, что за ним. */
static void remove_subtree(xhci_ctrl_t *c, uint8_t root_port,
                           uint32_t route, uint8_t depth) {
    uint32_t mask = (1u << (depth * 4u)) - 1u;
    for (uint8_t slot = 1; slot <= MAX_SLOTS; slot++) {
        usb_dev_t *d = &c->devs[slot];
        if (d->used && d->root_port == root_port && d->depth >= depth &&
            (d->route & mask) == route) {
            release_slot(c, slot);
            serial_write("[x86_64] USB device disconnected\n");
        }
    }
}

/* ---- Перечисление устройств и хабов ------------------------------------ */
static uint16_t speed_to_mps0(uint8_t speed) {
    if (speed == 3) return 64;   /* High Speed */
    if (speed >= 4) return 512;  /* SuperSpeed */
    return 8;                    /* Low / Full Speed */
}

static void enumerate_device(xhci_ctrl_t *c, uint8_t root_port, uint32_t route_str,
                             uint8_t speed, uint8_t depth,
                             uint8_t tt_hub_slot, uint8_t tt_port);
static void hub_port_attach(xhci_ctrl_t *c, uint8_t slot, uint8_t p);
static int hub_port_status(xhci_ctrl_t *c, uint8_t slot, uint8_t p,
                           uint16_t *status, uint16_t *change);

static void setup_hub(xhci_ctrl_t *c, uint8_t slot, uint8_t cfg_val, uint8_t dev_proto,
                      uint8_t root_port, uint32_t route_str, uint8_t speed, uint8_t depth,
                      uint8_t tt_hub_slot, uint8_t tt_port) {
    if (depth >= MAX_HUB_DEPTH) return;

    /* 1. SET_CONFIGURATION */
    if (!control_transfer(c, slot, 0x00, 9, cfg_val, 0, 0, NULL))
        return;

    /* 2. Читаем Hub Descriptor (USB 3.0 = 0x2A, USB 2.0/1.1 = 0x29) */
    uint8_t  num_ports = 0;
    uint32_t pwr_delay = 100;
    uint8_t  ttt       = 0;

    zero_mem(g_ctrl_buf, 64);
    if (speed >= 4) {
        control_transfer(c, slot, 0x20, 12, depth, 0, 0, NULL); /* SET_HUB_DEPTH */
        if (!control_transfer(c, slot, 0xA0, 6, 0x2A00, 0, 12, g_ctrl_buf))
            return;
        num_ports = g_ctrl_buf[2];
        pwr_delay = (uint32_t)g_ctrl_buf[5] * 2u;
    } else {
        if (!control_transfer(c, slot, 0xA0, 6, 0x2900, 0, 9, g_ctrl_buf))
            return;
        num_ports = g_ctrl_buf[2];
        uint16_t hub_char = (uint16_t)(g_ctrl_buf[3] | (g_ctrl_buf[4] << 8));
        ttt = (uint8_t)((hub_char >> 5) & 0x03);
        pwr_delay = (uint32_t)g_ctrl_buf[5] * 2u;
    }

    if (num_ports == 0) return;
    if (num_ports > 15) num_ports = 15; /* 4-битный порт в xHCI route string */
    if (pwr_delay < 100) pwr_delay = 100;

    /* 3. Сообщаем контроллеру xHCI, что этот слот является хабом */
    zero_mem(g_input_ctx, sizeof(g_input_ctx));
    uint32_t *icc = (uint32_t *)ctx_ptr(c, g_input_ctx, 0);
    icc[1] = 0x01u; /* Add Slot Context */

    uint32_t *sc = (uint32_t *)ctx_ptr(c, g_input_ctx, 1);
    uint32_t mtt = (speed == 3 && dev_proto == 2) ? (1u << 25) : 0u;
    sc[0] = (route_str & 0xFFFFFu) | ((uint32_t)speed << 20) | mtt | (1u << 26) | (1u << 27);
    sc[1] = ((uint32_t)root_port << 16) | ((uint32_t)num_ports << 24);
    sc[2] = (uint32_t)tt_hub_slot | ((uint32_t)tt_port << 8)
          | ((speed == 3) ? ((uint32_t)ttt << 16) : 0u);

    cmd_ring_push(c, x86_64_virt_to_phys(g_input_ctx), 0,
                  ((uint32_t)TRB_TYPE_CONF_EP << 10) | ((uint32_t)slot << 24));
    xhci_trb_t ev;
    if (!wait_event(c, TRB_TYPE_CMD_COMP_EV, 0, &ev)) return;
    if (((ev.status >> 24) & 0xFF) != 1) return;

    serial_write("[x86_64] USB Hub ready, scanning downstream ports...\n");

    /* 4. Включаем питание на всех портах хаба */
    for (uint8_t p = 1; p <= num_ports; p++) {
        control_transfer(c, slot, 0x23, 3, USB_HUB_FEAT_PORT_POWER, p, 0, NULL);
    }
    delay_ms(pwr_delay);

    c->devs[slot].hub_ports = num_ports;

    /* 5. Подключаем то, что уже воткнуто */
    for (uint8_t p = 1; p <= num_ports; p++) {
        uint16_t pstat, pchg;
        if (!hub_port_status(c, slot, p, &pstat, &pchg))
            continue;
        control_transfer(c, slot, 0x23, 1, USB_HUB_FEAT_C_PORT_CONN, p, 0, NULL);
        if (pstat & USB_HUB_PS_CONNECTION)
            hub_port_attach(c, slot, p);
    }
}

/* Читает wPortStatus/wPortChange порта хаба. */
static int hub_port_status(xhci_ctrl_t *c, uint8_t slot, uint8_t p,
                           uint16_t *status, uint16_t *change) {
    if (!control_transfer(c, slot, 0xA3, 0, 0, p, 4, g_ctrl_buf))
        return 0;
    *status = (uint16_t)(g_ctrl_buf[0] | (g_ctrl_buf[1] << 8));
    *change = (uint16_t)(g_ctrl_buf[2] | (g_ctrl_buf[3] << 8));
    return 1;
}

/* Сбрасывает занятый порт хаба и перечисляет устройство на нём. */
static void hub_port_attach(xhci_ctrl_t *c, uint8_t slot, uint8_t p) {
    const usb_dev_t h = c->devs[slot];
    uint8_t  speed = h.speed, depth = h.depth, root_port = h.root_port;
    uint8_t  tt_hub_slot = h.tt_slot, tt_port = h.tt_port;
    uint32_t route_str = h.route;
    uint16_t pstat, pchg;

    /* Сброс порта */
    if (!control_transfer(c, slot, 0x23, 3, USB_HUB_FEAT_PORT_RESET, p, 0, NULL))
        return;

    pchg = 0;
    for (int t = 0; t < 40; t++) {
        delay_ms(5);
        if (!control_transfer(c, slot, 0xA3, 0, 0, p, 4, g_ctrl_buf))
            break;
        pstat = (uint16_t)(g_ctrl_buf[0] | (g_ctrl_buf[1] << 8));
        pchg  = (uint16_t)(g_ctrl_buf[2] | (g_ctrl_buf[3] << 8));
        if ((pchg & USB_HUB_PC_RESET) || !(pstat & USB_HUB_PS_RESET))
            break;
    }
    control_transfer(c, slot, 0x23, 1, USB_HUB_FEAT_C_PORT_RESET, p, 0, NULL);
    control_transfer(c, slot, 0x23, 1, USB_HUB_FEAT_C_PORT_CONN, p, 0, NULL);
    delay_ms(20);

    if (!control_transfer(c, slot, 0xA3, 0, 0, p, 4, g_ctrl_buf))
        return;
    pstat = (uint16_t)(g_ctrl_buf[0] | (g_ctrl_buf[1] << 8));
    if (!(pstat & USB_HUB_PS_ENABLE))
        return;

    uint8_t child_speed;
    if (speed >= 4) {
        child_speed = 4; /* SuperSpeed */
    } else if (pstat & USB_HUB_PS_LOW_SPEED) {
        child_speed = 2; /* Low Speed */
    } else if (pstat & USB_HUB_PS_HIGH_SPEED) {
        child_speed = 3; /* High Speed */
    } else {
        child_speed = 1; /* Full Speed */
    }

    uint32_t child_route = route_str | ((uint32_t)(p & 0x0Fu) << (depth * 4u));
    uint8_t child_tt_slot = tt_hub_slot;
    uint8_t child_tt_port = tt_port;
    if (speed == 3 && (child_speed == 1 || child_speed == 2)) {
        child_tt_slot = slot;
        child_tt_port = p;
    }

    enumerate_device(c, root_port, child_route, child_speed,
                     (uint8_t)(depth + 1), child_tt_slot, child_tt_port);
}

static int configure_device(xhci_ctrl_t *c, uint8_t slot, uint8_t root_port,
                            uint32_t route_str, uint8_t speed, uint8_t depth,
                            uint8_t tt_hub_slot, uint8_t tt_port) {
    xhci_trb_t ev;

    /* 2. Address Device */
    uint16_t mps0 = speed_to_mps0(speed);
    zero_mem(c->dev_ctx[slot], sizeof(c->dev_ctx[slot]));
    zero_mem(g_input_ctx, sizeof(g_input_ctx));
    zero_mem(c->ep0_ring[slot], sizeof(c->ep0_ring[slot]));
    c->ep0_idx[slot]   = 0;
    c->ep0_cycle[slot] = 1;
    c->dcbaa[slot]     = x86_64_virt_to_phys(c->dev_ctx[slot]);

    uint32_t *icc = (uint32_t *)ctx_ptr(c, g_input_ctx, 0);
    icc[1] = 0x03u; /* Add Slot (bit 0) + EP0 (bit 1) */

    uint32_t *sc = (uint32_t *)ctx_ptr(c, g_input_ctx, 1);
    sc[0] = (route_str & 0xFFFFFu) | ((uint32_t)speed << 20) | (1u << 27);
    sc[1] = ((uint32_t)root_port << 16);
    sc[2] = (uint32_t)tt_hub_slot | ((uint32_t)tt_port << 8);

    uint32_t *ep0 = (uint32_t *)ctx_ptr(c, g_input_ctx, 2);
    ep0[1] = (3u << 1) | (4u << 3) | ((uint32_t)mps0 << 16);
    uint64_t ep0_phys = x86_64_virt_to_phys(&c->ep0_ring[slot][0]) | 1ULL;
    ep0[2] = (uint32_t)(ep0_phys & 0xFFFFFFFFu);
    ep0[3] = (uint32_t)(ep0_phys >> 32);
    ep0[4] = 8u;

    cmd_ring_push(c, x86_64_virt_to_phys(g_input_ctx), 0,
                  ((uint32_t)TRB_TYPE_ADDR_DEV << 10) | ((uint32_t)slot << 24));
    if (!wait_event(c, TRB_TYPE_CMD_COMP_EV, 0, &ev)) return 0;
    if (((ev.status >> 24) & 0xFF) != 1) return 0;

    /* 3. Get Device Descriptor (сначала 8 байт для уточнения bMaxPacketSize0) */
    zero_mem(g_ctrl_buf, 64);
    if (!control_transfer(c, slot, 0x80, 6, 0x0100, 0, 8, g_ctrl_buf))
        return 0;

    uint16_t real_mps0 = g_ctrl_buf[7];
    if (speed == 1 && (real_mps0 == 16 || real_mps0 == 32 || real_mps0 == 64)) {
        zero_mem(g_input_ctx, sizeof(g_input_ctx));
        icc = (uint32_t *)ctx_ptr(c, g_input_ctx, 0);
        icc[1] = 0x02u; /* Evaluate EP0 */
        ep0 = (uint32_t *)ctx_ptr(c, g_input_ctx, 2);
        ep0[1] = (3u << 1) | (4u << 3) | ((uint32_t)real_mps0 << 16);
        cmd_ring_push(c, x86_64_virt_to_phys(g_input_ctx), 0,
                      ((uint32_t)TRB_TYPE_EVAL_CTX << 10) | ((uint32_t)slot << 24));
        wait_event(c, TRB_TYPE_CMD_COMP_EV, 0, &ev);
    }

    if (!control_transfer(c, slot, 0x80, 6, 0x0100, 0, 18, g_ctrl_buf))
        return 0;

    uint8_t dev_class = g_ctrl_buf[4];
    uint8_t dev_proto = g_ctrl_buf[6];

    /* 4. Get Configuration Descriptor */
    zero_mem(g_ctrl_buf, 256);
    if (!control_transfer(c, slot, 0x80, 6, 0x0200, 0, 9, g_ctrl_buf))
        return 0;
    uint16_t total_len = (uint16_t)(g_ctrl_buf[2] | (g_ctrl_buf[3] << 8));
    if (total_len > 256) total_len = 256;
    if (!control_transfer(c, slot, 0x80, 6, 0x0200, 0, total_len, g_ctrl_buf))
        return 0;

    uint8_t cfg_val = g_ctrl_buf[5];

    /* Если это USB Hub — настраиваем его и рекурсивно сканируем его порты */
    if (dev_class == 0x09) {
        setup_hub(c, slot, cfg_val, dev_proto, root_port, route_str,
                  speed, depth, tt_hub_slot, tt_port);
        return c->devs[slot].hub_ports != 0;
    }

    /* Собираем все HID Boot интерфейсы (поддержка composite клавиатура+мышь) */
    typedef struct {
        uint8_t  iface;
        uint8_t  proto;
        uint8_t  dci;
        uint8_t  interval;
        uint16_t mps;
        uint16_t desc_len;   /* длина HID Report Descriptor */
    } hid_if_t;

    hid_if_t hids[4];
    int nhids = 0;

    uint16_t pos = 0;
    int in_hid_boot = 0;
    uint8_t cur_iface = 0, cur_proto = 0;
    uint16_t cur_desc_len = 0;
    int is_hub_iface = 0;

    while (pos + 2 <= total_len) {
        uint8_t dlen  = g_ctrl_buf[pos];
        uint8_t dtype = g_ctrl_buf[pos + 1];
        if (dlen < 2 || pos + dlen > total_len) break;

        if (dtype == 4 && dlen >= 9) { /* Interface Descriptor */
            uint8_t cls = g_ctrl_buf[pos + 5];
            uint8_t sub = g_ctrl_buf[pos + 6];
            uint8_t pro = g_ctrl_buf[pos + 7];
            if (cls == 0x09) {
                is_hub_iface = 1;
            }
            if (cls == 0x03 && sub == 0x01 && (pro == 1 || pro == 2)) {
                in_hid_boot = 1;
                cur_iface   = g_ctrl_buf[pos + 2];
                cur_proto   = pro;
                cur_desc_len = 0;
            } else {
                in_hid_boot = 0;
            }
        } else if (dtype == 0x21 && dlen >= 9 && in_hid_boot) { /* HID Descriptor */
            if (g_ctrl_buf[pos + 6] == 0x22)
                cur_desc_len = (uint16_t)(g_ctrl_buf[pos + 7] | (g_ctrl_buf[pos + 8] << 8));
        } else if (dtype == 5 && dlen >= 7 && in_hid_boot) { /* Endpoint Descriptor */
            uint8_t addr = g_ctrl_buf[pos + 2];
            uint8_t attr = g_ctrl_buf[pos + 3];
            if ((addr & 0x80) && (attr & 0x03) == 0x03 && nhids < 4) {
                uint8_t ep_num = addr & 0x0F;
                uint8_t dci    = (uint8_t)(ep_num * 2 + 1);
                uint16_t mps   = (uint16_t)(g_ctrl_buf[pos + 4] | (g_ctrl_buf[pos + 5] << 8));
                if (mps == 0 || mps > 64) mps = 8;
                if (dci < 32) {
                    hids[nhids].iface    = cur_iface;
                    hids[nhids].proto    = cur_proto;
                    hids[nhids].dci      = dci;
                    hids[nhids].interval = g_ctrl_buf[pos + 6];
                    hids[nhids].mps      = mps;
                    hids[nhids].desc_len = cur_desc_len;
                    nhids++;
                }
                in_hid_boot = 0; /* ждём следующий интерфейс */
            }
        }
        pos = (uint16_t)(pos + dlen);
    }

    if (is_hub_iface) {
        setup_hub(c, slot, cfg_val, dev_proto, root_port, route_str,
                  speed, depth, tt_hub_slot, tt_port);
        return c->devs[slot].hub_ports != 0;
    }

    if (nhids == 0) return 0;

    /* 5. Configure Endpoint сразу для всех найденных HID Interrupt IN */
    zero_mem(g_input_ctx, sizeof(g_input_ctx));
    icc = (uint32_t *)ctx_ptr(c, g_input_ctx, 0);
    uint32_t add_flags = 1u;
    uint8_t  max_dci   = 1;

    int allocated[4];
    int nalloc = 0;

    for (int i = 0; i < nhids; i++) {
        int hid_id = 0;
        while (hid_id < XHCI_MAX_HID_DEVS && g_intr[hid_id].used) hid_id++;
        if (hid_id == XHCI_MAX_HID_DEVS) break;
        if (hid_id >= g_intr_count) g_intr_count = hid_id + 1;
        g_intr[hid_id].used = 1;
        allocated[nalloc++] = hid_id;

        zero_mem(g_intr_ring[hid_id], sizeof(g_intr_ring[hid_id]));
        g_intr[hid_id].active   = 0;
        g_intr[hid_id].ctrl_idx = (uint8_t)c->index;
        g_intr[hid_id].slot     = slot;
        g_intr[hid_id].dci      = hids[i].dci;
        g_intr[hid_id].max_pkt  = hids[i].mps;
        g_intr[hid_id].idx      = 0;
        g_intr[hid_id].cycle    = 1;

        add_flags |= (1u << hids[i].dci);
        if (hids[i].dci > max_dci) max_dci = hids[i].dci;

        uint8_t interval = (speed >= 3) ? 6 : 3;
        if (hids[i].interval > 0 && hids[i].interval < 16 && speed < 3) interval = 4;

        uint32_t *epc = (uint32_t *)ctx_ptr(c, g_input_ctx, 1 + hids[i].dci);
        epc[0] = ((uint32_t)interval << 16);
        epc[1] = (3u << 1) | (7u << 3) | ((uint32_t)hids[i].mps << 16);
        uint64_t intr_phys = x86_64_virt_to_phys(&g_intr_ring[hid_id][0]) | 1ULL;
        epc[2] = (uint32_t)(intr_phys & 0xFFFFFFFFu);
        epc[3] = (uint32_t)(intr_phys >> 32);
        epc[4] = (uint32_t)hids[i].mps;
    }

    if (nalloc == 0) return 0;

    icc[1] = add_flags;
    sc = (uint32_t *)ctx_ptr(c, g_input_ctx, 1);
    sc[0] = (route_str & 0xFFFFFu) | ((uint32_t)speed << 20) | ((uint32_t)max_dci << 27);
    sc[1] = ((uint32_t)root_port << 16);
    sc[2] = (uint32_t)tt_hub_slot | ((uint32_t)tt_port << 8);

    cmd_ring_push(c, x86_64_virt_to_phys(g_input_ctx), 0,
                  ((uint32_t)TRB_TYPE_CONF_EP << 10) | ((uint32_t)slot << 24));
    if (!wait_event(c, TRB_TYPE_CMD_COMP_EV, 0, &ev)) return 0;
    if (((ev.status >> 24) & 0xFF) != 1) return 0;

    /* 6. SET_CONFIGURATION + SET_PROTOCOL(Boot) + SET_IDLE(0) */
    if (!control_transfer(c, slot, 0x00, 9, cfg_val, 0, 0, NULL))
        return 0;

    for (int i = 0; i < nalloc; i++) {
        int hid_id = allocated[i];
        usb_hid_register_device(hid_id, hids[i].proto, hids[i].mps);

        /* Мышь: формат берём из её Report Descriptor. Не все устройства
         * честно переходят в Boot Protocol, и оси тогда «съезжают». */
        int report_len = 0;
        uint16_t dl = hids[i].desc_len;
        if (hids[i].proto == 2 && dl > 0 && dl <= sizeof(g_report_desc)) {
            zero_mem(g_report_desc, sizeof(g_report_desc));
            if (control_transfer(c, slot, 0x81, 6, 0x2200, hids[i].iface, dl, g_report_desc))
                report_len = usb_hid_set_report_descriptor(hid_id, g_report_desc, dl);
        }
        /* SET_PROTOCOL: 1 — Report, 0 — Boot */
        control_transfer(c, slot, 0x21, 11, report_len ? 1 : 0, hids[i].iface, 0, NULL);

        /* Отчёт может быть длиннее одного пакета. */
        if (report_len > hids[i].mps) {
            uint32_t want = ((uint32_t)report_len + hids[i].mps - 1u) /
                            hids[i].mps * hids[i].mps;
            g_intr[hid_id].max_pkt = (uint16_t)(want > 64u ? 64u : want);
        }
    }

    /* SET_IDLE — после настройки всех интерфейсов: мыши нередко отвечают на
     * него STALL, и следующие запросы по EP0 уже не прошли бы. */
    for (int i = 0; i < nalloc; i++)
        control_transfer(c, slot, 0x21, 10, 0, hids[i].iface, 0, NULL);

    for (int i = 0; i < nalloc; i++) {
        g_intr[allocated[i]].active = 1;
        intr_arm(allocated[i]);
    }
    return 1;
}

static void enumerate_device(xhci_ctrl_t *c, uint8_t root_port, uint32_t route_str,
                             uint8_t speed, uint8_t depth,
                             uint8_t tt_hub_slot, uint8_t tt_port) {
    /* 1. Enable Slot */
    cmd_ring_push(c, 0, 0, (uint32_t)TRB_TYPE_ENABLE_SLOT << 10);
    xhci_trb_t ev;
    if (!wait_event(c, TRB_TYPE_CMD_COMP_EV, 0, &ev)) return;
    if (((ev.status >> 24) & 0xFF) != 1) return;
    uint8_t slot = (uint8_t)((ev.control >> 24) & 0xFF);
    if (slot == 0 || slot > MAX_SLOTS) return;

    usb_dev_t *d = &c->devs[slot];
    d->used = 1;
    d->root_port = root_port;
    d->route = route_str;
    d->speed = speed;
    d->depth = depth;
    d->tt_slot = tt_hub_slot;
    d->tt_port = tt_port;
    d->hub_ports = 0;

    /* Неудача или неподдерживаемое устройство: слот сразу возвращаем,
     * иначе после нескольких переподключений они закончатся. */
    if (!configure_device(c, slot, root_port, route_str, speed, depth,
                          tt_hub_slot, tt_port))
        release_slot(c, slot);
    else
        serial_write("[x86_64] USB device connected\n");
}


static void setup_root_port(xhci_ctrl_t *c, uint8_t port_idx) {
    uint32_t port_off = XHCI_OP_PORTSC_BASE + (uint32_t)port_idx * 0x10u;
    uint32_t portsc = mmio_r32(c->op, port_off);
    if (!(portsc & PORTSC_CCS))
        return;

    if (!(portsc & PORTSC_PED)) {
        mmio_w32(c->op, port_off, (portsc & ~PORTSC_RW1C_BITS) | PORTSC_PR);
        for (int t = 0; t < 40; t++) {
            delay_ms(5);
            portsc = mmio_r32(c->op, port_off);
            if (portsc & PORTSC_PRC) break;
        }
        mmio_w32(c->op, port_off, (portsc & ~PORTSC_RW1C_BITS) | PORTSC_PRC);
        delay_ms(20);
        portsc = mmio_r32(c->op, port_off);
    }
    if (!(portsc & PORTSC_PED))
        return;

    uint8_t speed = (uint8_t)((portsc >> 10) & 0xF);
    enumerate_device(c, (uint8_t)(port_idx + 1), 0, speed, 0, 0, 0);
}

/* ---- Горячее подключение ----------------------------------------------- */
static void scan_root_ports(xhci_ctrl_t *c) {
    for (uint8_t p = 0; p < c->max_ports; p++) {
        uint32_t off = XHCI_OP_PORTSC_BASE + (uint32_t)p * 0x10u;
        uint32_t portsc = mmio_r32(c->op, off);
        if (!(portsc & PORTSC_CSC)) continue;
        mmio_w32(c->op, off, (portsc & ~PORTSC_RW1C_BITS) | PORTSC_CSC);

        remove_subtree(c, (uint8_t)(p + 1), 0, 0);
        if (mmio_r32(c->op, off) & PORTSC_CCS) {
            delay_ms(100);              /* дребезг контактов */
            setup_root_port(c, p);
        }
    }
}

static void scan_hubs(xhci_ctrl_t *c) {
    for (uint8_t slot = 1; slot <= MAX_SLOTS; slot++) {
        for (uint8_t p = 1; c->devs[slot].used && p <= c->devs[slot].hub_ports; p++) {
            uint16_t pstat, pchg;
            if (!hub_port_status(c, slot, p, &pstat, &pchg))
                break;                  /* сам хаб, вероятно, уже выдернут */
            if (!(pchg & 0x0001u)) continue; /* C_PORT_CONNECTION */
            control_transfer(c, slot, 0x23, 1, USB_HUB_FEAT_C_PORT_CONN, p, 0, NULL);

            const usb_dev_t *h = &c->devs[slot];
            uint32_t route = h->route | ((uint32_t)p << (h->depth * 4u));
            remove_subtree(c, h->root_port, route, (uint8_t)(h->depth + 1));
            if (pstat & USB_HUB_PS_CONNECTION) {
                delay_ms(100);
                hub_port_attach(c, slot, p);
            }
        }
    }
}

/* Вызывается только из xhci_poll(), не из обработчика событий: перечисление
 * само ждёт события, и повторный вход сломал бы его. */
static void hotplug_poll(void) {
    static uint64_t next_root, next_hub;
    uint64_t now = hal_time_ms();
    if (now < next_root) return;
    next_root = now + ROOT_SCAN_MS;

    int hubs = now >= next_hub;
    if (hubs) next_hub = now + HUB_SCAN_MS;

    for (int ci = 0; ci < g_ctrl_count; ci++) {
        if (!g_ctrls[ci].ready) continue;
        scan_root_ports(&g_ctrls[ci]);
        if (hubs) scan_hubs(&g_ctrls[ci]);
    }
}

/* ---- BIOS/UEFI Handoff ------------------------------------------------- */
static void xhci_bios_handoff(xhci_ctrl_t *c, uint32_t hccparams1) {
    uint32_t xecp = (hccparams1 >> 16) & 0xFFFFu;
    if (xecp == 0) return;

    uint32_t off = xecp << 2;
    for (int guard = 0; guard < 64 && off != 0; guard++) {
        uint32_t cap = mmio_r32(c->cap, off);
        uint8_t id = (uint8_t)(cap & 0xFF);
        if (id == 1) { /* USB Legacy Support */
            if (cap & (1u << 16)) {
                mmio_w32(c->cap, off, cap | (1u << 24));
                for (int t = 0; t < 100; t++) {
                    if (!(mmio_r32(c->cap, off) & (1u << 16)))
                        break;
                    delay_ms(5);
                }
            }
            break;
        }
        uint8_t next = (uint8_t)((cap >> 8) & 0xFF);
        if (next == 0) break;
        off += (uint32_t)next << 2;
    }
}

static int setup_scratchpad(xhci_ctrl_t *c) {
    uint32_t p2 = mmio_r32(c->cap, XHCI_CAP_HCSPARAMS2);
    uint32_t count = (((p2 >> 21) & 0x1Fu) << 5) | ((p2 >> 27) & 0x1Fu);
    if (count == 0) return 1;

    /* Массив указателей должен быть выровнен на 64 байта (8 элементов). */
    uint32_t first = (g_scratch_used + 7u) & ~7u;
    if (first + count > XHCI_SCRATCH_PAGES) return 0;

    for (uint32_t i = first; i < first + count; i++) {
        zero_mem(g_scratch[i], sizeof(g_scratch[i]));
        g_scratch_ptrs[i] = x86_64_virt_to_phys(g_scratch[i]);
    }
    c->dcbaa[0] = x86_64_virt_to_phys(&g_scratch_ptrs[first]);
    g_scratch_used = first + count;
    return 1;
}

static int init_one_controller(xhci_ctrl_t *c, int idx, const pci_addr_t *addr) {
    zero_mem(c, sizeof(*c));
    c->index = idx;

    pci_enable_bus_master(addr->bus, addr->dev, addr->func);
    uint64_t bar0 = pci_read_bar64(addr->bus, addr->dev, addr->func, 0);
    if (bar0 == 0) return 0;

    c->cap = (volatile uint8_t *)x86_64_map_mmio(bar0, 0x10000);
    if (!c->cap) return 0;

    uint32_t cap0       = mmio_r32(c->cap, XHCI_CAP_CAPLENGTH);
    uint8_t  caplen     = (uint8_t)(cap0 & 0xFF);
    uint32_t hcsparams1 = mmio_r32(c->cap, XHCI_CAP_HCSPARAMS1);
    uint32_t hccparams1 = mmio_r32(c->cap, XHCI_CAP_HCCPARAMS1);
    uint32_t dboff      = mmio_r32(c->cap, XHCI_CAP_DBOFF) & ~0x3u;
    uint32_t rtsoff     = mmio_r32(c->cap, XHCI_CAP_RTSOFF) & ~0x1Fu;

    c->op = c->cap + caplen;
    c->db = c->cap + dboff;
    c->rt = c->cap + rtsoff;

    c->max_slots = (uint8_t)(hcsparams1 & 0xFF);
    c->max_ports = (uint8_t)((hcsparams1 >> 24) & 0xFF);
    c->csz       = (uint8_t)((hccparams1 >> 2) & 1);
    if (c->max_slots > MAX_SLOTS) c->max_slots = MAX_SLOTS;

    xhci_bios_handoff(c, hccparams1);

    /* Остановка и сброс контроллера */
    uint32_t cmd = mmio_r32(c->op, XHCI_OP_USBCMD);
    mmio_w32(c->op, XHCI_OP_USBCMD, cmd & ~USBCMD_RS);
    for (int t = 0; t < 100; t++) {
        if (mmio_r32(c->op, XHCI_OP_USBSTS) & USBSTS_HCH) break;
        delay_ms(2);
    }

    mmio_w32(c->op, XHCI_OP_USBCMD, USBCMD_HCRST);
    for (int t = 0; t < 200; t++) {
        uint32_t cr = mmio_r32(c->op, XHCI_OP_USBCMD);
        uint32_t sr = mmio_r32(c->op, XHCI_OP_USBSTS);
        if (!(cr & USBCMD_HCRST) && !(sr & USBSTS_CNR)) break;
        delay_ms(5);
    }

    if (!setup_scratchpad(c)) {
        serial_write("[x86_64] xHCI: not enough scratchpad memory\n");
        return 0;
    }

    c->cmd_idx = 0; c->cmd_cycle = 1;
    c->evt_idx = 0; c->evt_cycle = 1;

    mmio_w32(c->op, XHCI_OP_CONFIG, c->max_slots);
    mmio_w64(c->op, XHCI_OP_DCBAAP, x86_64_virt_to_phys(c->dcbaa));
    mmio_w64(c->op, XHCI_OP_CRCR, x86_64_virt_to_phys(c->cmd_ring) | 1ULL);

    c->erst[0].ring_base = x86_64_virt_to_phys(c->evt_ring);
    c->erst[0].ring_size = EVT_RING_SIZE;
    c->erst[0].rsvd      = 0;

    mmio_w32(c->rt, 0x20 + 0x08, 1); /* ERSTSZ = 1 */
    mmio_w64(c->rt, 0x20 + 0x18, x86_64_virt_to_phys(c->evt_ring));
    mmio_w64(c->rt, 0x20 + 0x10, x86_64_virt_to_phys(c->erst));

    mmio_w32(c->op, XHCI_OP_USBCMD, USBCMD_RS);
    for (int t = 0; t < 100; t++) {
        if (!(mmio_r32(c->op, XHCI_OP_USBSTS) & USBSTS_HCH)) break;
        delay_ms(2);
    }

    c->ready = 1;
    serial_write("[x86_64] xHCI controller initialized, scanning ports...\n");

    for (uint8_t p = 0; p < c->max_ports; p++) {
        uint32_t off = XHCI_OP_PORTSC_BASE + (uint32_t)p * 0x10u;
        uint32_t portsc = mmio_r32(c->op, off);
        mmio_w32(c->op, off, (portsc & ~PORTSC_RW1C_BITS) | PORTSC_CSC);
        setup_root_port(c, p);
    }
    return 1;
}

/* ---- Публичный API ----------------------------------------------------- */
int xhci_init(void) {
    if (g_ctrl_count > 0) return 1;

    pci_addr_t addrs[XHCI_MAX_CTRLS];
    int found = pci_find_class_all(0x0C, 0x03, 0x30, addrs, XHCI_MAX_CTRLS);
    if (found == 0) return 0;

    g_intr_count = 0;
    zero_mem(g_intr, sizeof(g_intr));

    for (int i = 0; i < found; i++) {
        if (init_one_controller(&g_ctrls[g_ctrl_count], g_ctrl_count, &addrs[i]))
            g_ctrl_count++;
    }
    return g_ctrl_count > 0;
}

void xhci_poll(void) {
    for (int ci = 0; ci < g_ctrl_count; ci++) {
        xhci_ctrl_t *c = &g_ctrls[ci];
        if (!c->ready) continue;
        for (int limit = 0; limit < 32; limit++) {
            xhci_trb_t *ev = &c->evt_ring[c->evt_idx];
            if ((ev->control & TRB_CYCLE) != c->evt_cycle)
                break;
            xhci_trb_t copy = *ev;
            c->evt_idx++;
            if (c->evt_idx == EVT_RING_SIZE) {
                c->evt_idx = 0;
                c->evt_cycle ^= 1;
            }
            uint64_t erdp = x86_64_virt_to_phys(&c->evt_ring[c->evt_idx]) | (1ULL << 3);
            mmio_w64(c->rt, 0x20 + 0x18, erdp);
            handle_event(c, &copy);
        }
    }
    hotplug_poll();
}

int xhci_is_ready(void) { return g_ctrl_count > 0; }
