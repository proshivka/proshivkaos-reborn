/* arch/x86_64/usb_hid.c — разбор USB HID Boot Protocol (клавиатура и мышь).
 *
 * Работает поверх нескольких контроллеров xHCI и нескольких HID-интерфейсов
 * (в том числе составных устройств: один слот — и клавиатура, и мышь).
 * Каждый HID-интерфейс получает свой dev_id (0..XHCI_MAX_HID_DEVS-1),
 * который назначает драйвер xHCI при регистрации.
 */
#include <stdint.h>

#include "xhci.h"
#include "hal.h"
#include "mouse.h"

#define HID_MAX_DEVS   XHCI_MAX_HID_DEVS
#define HID_PROTO_KBD   1
#define HID_PROTO_MOUSE 2

static uint8_t g_dev_proto[HID_MAX_DEVS];
static uint8_t g_prev_keys[HID_MAX_DEVS][6];
static uint8_t g_dev_buttons[HID_MAX_DEVS];

/* ---- Очередь клавиатуры ------------------------------------------------ */
#define KBD_Q_SIZE 64
static int g_kbd_q[KBD_Q_SIZE];
static int g_kbd_head = 0, g_kbd_tail = 0;
void keyboard_toggle_layout(void);   /* arch/x86/keyboard.c */
static int g_kbd_last_mods = 0;
static uint8_t g_prev_mod = 0;        /* модификаторы прошлого отчёта: переключаем раскладку по фронту */   /* модификаторы клавиши, выданной последним usb_hid_kbd_poll() */

static void kbd_push(int key) {
    int next = (g_kbd_head + 1) % KBD_Q_SIZE;
    if (next == g_kbd_tail) return;
    g_kbd_q[g_kbd_head] = key;
    g_kbd_head = next;
}

/* ---- Очередь мыши ------------------------------------------------------ */
#define MOUSE_Q_SIZE 64
static mouse_event_t g_mouse_q[MOUSE_Q_SIZE];
static int g_mouse_head = 0, g_mouse_tail = 0;

static void mouse_push(int dx, int dy, int left, int right, int middle) {
    int next = (g_mouse_head + 1) % MOUSE_Q_SIZE;
    if (next == g_mouse_tail) return;
    g_mouse_q[g_mouse_head].dx    = dx;
    g_mouse_q[g_mouse_head].dy    = dy;
    g_mouse_q[g_mouse_head].left  = left;
    g_mouse_q[g_mouse_head].right = right;
    g_mouse_q[g_mouse_head].middle = middle;
    g_mouse_head = next;
}

/* ---- Таблицы HID Usage ID (Page 0x07) -> ASCII ------------------------- */
static const char hid_ascii_lo[128] = {
    [0x04] = 'a', 'b', 'c', 'd', 'e', 'f', 'g', 'h', 'i', 'j', 'k', 'l', 'm',
    [0x11] = 'n', 'o', 'p', 'q', 'r', 's', 't', 'u', 'v', 'w', 'x', 'y', 'z',
    [0x1E] = '1', '2', '3', '4', '5', '6', '7', '8', '9', '0',
    [0x28] = '\n', '\x1B', '\b', '\t', ' ', '-', '=', '[', ']', '\\', 0, ';', '\'', '`', ',', '.', '/'
};

static const char hid_ascii_hi[128] = {
    [0x04] = 'A', 'B', 'C', 'D', 'E', 'F', 'G', 'H', 'I', 'J', 'K', 'L', 'M',
    [0x11] = 'N', 'O', 'P', 'Q', 'R', 'S', 'T', 'U', 'V', 'W', 'X', 'Y', 'Z',
    [0x1E] = '!', '@', '#', '$', '%', '^', '&', '*', '(', ')',
    [0x28] = '\n', '\x1B', '\b', '\t', ' ', '_', '+', '{', '}', '|', 0, ':', '"', '~', '<', '>', '?'
};

static int hid_usage_to_key(uint8_t usage, uint8_t mod) {
    switch (usage) {
        case 0x4A: return HAL_KEY_HOME;
        case 0x4B: return HAL_KEY_PAGE_UP;
        case 0x4C: return HAL_KEY_DEL;
        case 0x4D: return HAL_KEY_END;
        case 0x4E: return HAL_KEY_PAGE_DOWN;
        case 0x4F: return HAL_KEY_RIGHT;
        case 0x50: return HAL_KEY_LEFT;
        case 0x51: return HAL_KEY_DOWN;
        case 0x52: return HAL_KEY_UP;
        default: break;
    }
    if (usage >= 128) return -1;

    int shift = (mod & 0x22) != 0; /* Left Shift (0x02) | Right Shift (0x20) */
    int ctrl  = (mod & 0x11) != 0; /* Left Ctrl (0x01)  | Right Ctrl (0x10) */

    char ch = shift ? hid_ascii_hi[usage] : hid_ascii_lo[usage];
    if (ch == 0) return -1;
    if (ctrl && usage >= 0x04 && usage <= 0x1D)
        return (int)(usage - 0x04 + 1); /* Ctrl+A..Z -> 1..26 */
    return (int)(uint8_t)ch;
}

/* Где в отчёте мыши лежат кнопки и оси (смещения в битах, без Report ID). */
typedef struct {
    uint8_t  valid, id;                 /* id = 0: отчёты без Report ID */
    uint16_t btn_off, x_off, y_off;
    uint8_t  btn_count, x_size, y_size;
} mouse_layout_t;

static mouse_layout_t g_layout[HID_MAX_DEVS];

/* Разбирает HID Report Descriptor мыши. Возвращает длину отчёта в байтах
 * или 0, если относительные X/Y не найдены (тогда остаётся Boot Protocol). */
int usb_hid_set_report_descriptor(int dev_id, const uint8_t *d, uint16_t len) {
    if (dev_id < 0 || dev_id >= HID_MAX_DEVS || !d) return 0;

    mouse_layout_t m = {0};
    uint16_t bits[256];                 /* длина каждого отчёта по его ID */
    for (int i = 0; i < 256; i++) bits[i] = 0;

    uint32_t page = 0, size = 0, count = 0, id = 0;
    uint32_t usages[16], nusage = 0, umin = 0;
    int have_x = 0, have_y = 0;
    uint8_t x_id = 0, y_id = 0, btn_id = 0;

    for (uint32_t pos = 0; pos < len; ) {
        uint8_t  p = d[pos++];
        uint32_t n = (p & 3) == 3 ? 4u : (uint32_t)(p & 3);
        if (pos + n > len) break;
        uint32_t v = 0;
        for (uint32_t i = 0; i < n; i++) v |= (uint32_t)d[pos + i] << (8 * i);
        pos += n;

        switch (p & 0xFC) {
            case 0x04: page = v; break;                  /* Usage Page */
            case 0x74: size = v; break;                  /* Report Size */
            case 0x94: count = v; break;                 /* Report Count */
            case 0x84: id = v & 0xFF; break;             /* Report ID */
            case 0x08: if (nusage < 16) usages[nusage++] = v; break;
            case 0x18: umin = v; break;                  /* Usage Minimum */
            case 0x80: {                                 /* Input */
                if (size > 32 || count > 256) return 0;
                uint32_t off = bits[id];
                int data = !(v & 1), rel = (v & 4) != 0;
                if (data && page == 9 && size == 1 && umin <= 1 && !m.btn_count) {
                    m.btn_off = (uint16_t)off;
                    m.btn_count = (uint8_t)(count > 3 ? 3 : count);
                    btn_id = (uint8_t)id;
                }
                if (data && rel && page == 1 && size >= 2 && size <= 16) {
                    for (uint32_t i = 0; i < count && nusage; i++) {
                        uint32_t use = usages[i < nusage ? i : nusage - 1];
                        if (use == 0x30 && !have_x) {
                            m.x_off = (uint16_t)(off + i * size);
                            m.x_size = (uint8_t)size; x_id = (uint8_t)id; have_x = 1;
                        } else if (use == 0x31 && !have_y) {
                            m.y_off = (uint16_t)(off + i * size);
                            m.y_size = (uint8_t)size; y_id = (uint8_t)id; have_y = 1;
                        }
                    }
                }
                if (off + size * count > 512) return 0;  /* длиннее 64 байт */
                bits[id] = (uint16_t)(off + size * count);
                nusage = 0; umin = 0;
                break;
            }
            case 0x90: case 0xB0: case 0xA0: case 0xC0:  /* прочие Main */
                nusage = 0; umin = 0;
                break;
            default: break;
        }
    }

    if (!have_x || !have_y || x_id != y_id) return 0;
    if (btn_id != x_id) m.btn_count = 0;
    m.id = x_id;
    m.valid = 1;
    g_layout[dev_id] = m;
    return (bits[x_id] + 7) / 8 + (x_id ? 1 : 0);
}

static int get_signed(const uint8_t *data, uint32_t off, uint32_t size) {
    int v = 0;
    for (uint32_t i = 0; i < size; i++)
        v |= ((data[(off + i) / 8] >> ((off + i) % 8)) & 1) << i;
    if (v & (1 << (size - 1))) v -= 1 << size;
    return v;
}

static void mouse_report(int dev_id, const uint8_t *data, uint16_t len) {
    const mouse_layout_t *m = &g_layout[dev_id];
    if (m->id) {
        if (len < 1 || data[0] != m->id) return;   /* другой отчёт */
        data++; len--;
    }
    uint32_t avail = (uint32_t)len * 8u;
    if (m->x_off + m->x_size > avail || m->y_off + m->y_size > avail) return;

    uint8_t btns = 0;
    for (uint32_t i = 0; i < m->btn_count && m->btn_off + i < avail; i++)
        btns |= (uint8_t)(((data[(m->btn_off + i) / 8] >> ((m->btn_off + i) % 8)) & 1) << i);
    g_dev_buttons[dev_id] = btns;
    mouse_push(get_signed(data, m->x_off, m->x_size),
               get_signed(data, m->y_off, m->y_size),
               btns & 1, (btns >> 1) & 1, (btns >> 2) & 1);
}

void usb_hid_register_device(int dev_id, uint8_t protocol, uint16_t max_pkt) {
    (void)max_pkt;
    if (dev_id < 0 || dev_id >= HID_MAX_DEVS) return;
    g_dev_proto[dev_id] = protocol;
    g_layout[dev_id].valid = 0;
    for (int i = 0; i < 6; i++) g_prev_keys[dev_id][i] = 0;
}

/* Устройство выдернули: отпускаем зажатое, чтобы окно не «тащилось» дальше. */
void usb_hid_unregister_device(int dev_id) {
    if (dev_id < 0 || dev_id >= HID_MAX_DEVS) return;
    if (g_dev_proto[dev_id] == HID_PROTO_MOUSE && g_dev_buttons[dev_id])
        mouse_push(0, 0, 0, 0, 0);
    if (g_dev_proto[dev_id] == HID_PROTO_KBD)
        g_prev_mod = 0;
    g_dev_buttons[dev_id] = 0;
    g_dev_proto[dev_id] = 0;
}

void usb_hid_on_report(int dev_id, const uint8_t *data, uint16_t len) {
    if (dev_id < 0 || dev_id >= HID_MAX_DEVS || !data) return;
    uint8_t proto = g_dev_proto[dev_id];

    if (proto == HID_PROTO_KBD && len >= 8) {
        uint8_t mod = data[0];

        /* Переключение раскладки: Alt+Shift или Ctrl+Shift (по фронту, как у PS/2). */
        {
            int alt = (mod & 0x44) != 0, ctl = (mod & 0x11) != 0, sh = (mod & 0x22) != 0;
            int palt = (g_prev_mod & 0x44) != 0, pctl = (g_prev_mod & 0x11) != 0, psh = (g_prev_mod & 0x22) != 0;
            int now  = sh && (alt || ctl);
            int prev = psh && (palt || pctl);
            if (now && !prev) keyboard_toggle_layout();
            g_prev_mod = mod;
        }

        for (int i = 2; i < 8; i++) {
            uint8_t u = data[i];
            if (u == 0 || u == 1) continue; /* Empty / ErrorRollOver */
            int already = 0;
            for (int j = 0; j < 6; j++) {
                if (g_prev_keys[dev_id][j] == u) { already = 1; break; }
            }
            if (!already) {
                int key = hid_usage_to_key(u, mod);
                /* Модификаторы едут в очереди вместе с клавишей (биты 16..17:
                 * Alt, Shift), чтобы не потерять их до опроса. */
                int m = ((mod & 0x44) ? 1 : 0) | ((mod & 0x22) ? 2 : 0);
                if (key != -1) kbd_push(key | (m << 16));
            }
        }
        for (int i = 0; i < 6; i++) g_prev_keys[dev_id][i] = data[2 + i];
    } else if (proto == HID_PROTO_MOUSE && g_layout[dev_id].valid) {
        mouse_report(dev_id, data, len);
    } else if (proto == HID_PROTO_MOUSE && len >= 3) {
        uint8_t btns = data[0];
        int8_t dx = (int8_t)data[1];
        int8_t dy = (int8_t)data[2];
        g_dev_buttons[dev_id] = btns & 7;
        mouse_push((int)dx, (int)dy, (btns & 1) ? 1 : 0, (btns & 2) ? 1 : 0,
                   (btns & 4) ? 1 : 0);
    }
}

int usb_hid_kbd_poll(void) {
    xhci_poll();
    if (g_kbd_head == g_kbd_tail) return -1;
    int key = g_kbd_q[g_kbd_tail];
    g_kbd_tail = (g_kbd_tail + 1) % KBD_Q_SIZE;
    g_kbd_last_mods = (key >> 16) & 3;
    return key & 0xFFFF;
}

int usb_hid_kbd_mods(void) {
    return g_kbd_last_mods;
}

int usb_hid_mouse_poll(mouse_event_t *ev) {
    xhci_poll();
    if (g_mouse_head == g_mouse_tail) return 0;
    *ev = g_mouse_q[g_mouse_tail];
    g_mouse_tail = (g_mouse_tail + 1) % MOUSE_Q_SIZE;
    return 1;
}
