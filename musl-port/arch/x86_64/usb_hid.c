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

/* ---- Очередь клавиатуры ------------------------------------------------ */
#define KBD_Q_SIZE 64
static int g_kbd_q[KBD_Q_SIZE];
static int g_kbd_head = 0, g_kbd_tail = 0;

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

static void mouse_push(int dx, int dy, int left, int right) {
    int next = (g_mouse_head + 1) % MOUSE_Q_SIZE;
    if (next == g_mouse_tail) return;
    g_mouse_q[g_mouse_head].dx    = dx;
    g_mouse_q[g_mouse_head].dy    = dy;
    g_mouse_q[g_mouse_head].left  = left;
    g_mouse_q[g_mouse_head].right = right;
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

void usb_hid_register_device(int dev_id, uint8_t protocol, uint16_t max_pkt) {
    (void)max_pkt;
    if (dev_id < 0 || dev_id >= HID_MAX_DEVS) return;
    g_dev_proto[dev_id] = protocol;
    for (int i = 0; i < 6; i++) g_prev_keys[dev_id][i] = 0;
}

void usb_hid_on_report(int dev_id, const uint8_t *data, uint16_t len) {
    if (dev_id < 0 || dev_id >= HID_MAX_DEVS || !data) return;
    uint8_t proto = g_dev_proto[dev_id];

    if (proto == HID_PROTO_KBD && len >= 8) {
        uint8_t mod = data[0];
        for (int i = 2; i < 8; i++) {
            uint8_t u = data[i];
            if (u == 0 || u == 1) continue; /* Empty / ErrorRollOver */
            int already = 0;
            for (int j = 0; j < 6; j++) {
                if (g_prev_keys[dev_id][j] == u) { already = 1; break; }
            }
            if (!already) {
                int key = hid_usage_to_key(u, mod);
                if (key != -1) kbd_push(key);
            }
        }
        for (int i = 0; i < 6; i++) g_prev_keys[dev_id][i] = data[2 + i];
    } else if (proto == HID_PROTO_MOUSE && len >= 3) {
        uint8_t btns = data[0];
        int8_t dx = (int8_t)data[1];
        int8_t dy = (int8_t)data[2];
        mouse_push((int)dx, (int)dy, (btns & 1) ? 1 : 0, (btns & 2) ? 1 : 0);
    }
}

int usb_hid_kbd_poll(void) {
    xhci_poll();
    if (g_kbd_head == g_kbd_tail) return -1;
    int key = g_kbd_q[g_kbd_tail];
    g_kbd_tail = (g_kbd_tail + 1) % KBD_Q_SIZE;
    return key;
}

int usb_hid_mouse_poll(mouse_event_t *ev) {
    xhci_poll();
    if (g_mouse_head == g_mouse_tail) return 0;
    *ev = g_mouse_q[g_mouse_tail];
    g_mouse_tail = (g_mouse_tail + 1) % MOUSE_Q_SIZE;
    return 1;
}
