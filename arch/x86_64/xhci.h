/* arch/x86_64/xhci.h — драйвер контроллеров USB 3.0 xHCI с поддержкой USB-хабов (polling). */
#ifndef ARCH_X86_64_XHCI_H
#define ARCH_X86_64_XHCI_H

#include <stdint.h>

#define XHCI_MAX_HID_DEVS 16

int  xhci_init(void);
void xhci_poll(void);
int  xhci_is_ready(void);

/* Вызывается из xhci.c при обнаружении HID-интерфейса (Boot Protocol)
 * и при получении очередного Interrupt IN репорта. */
void usb_hid_register_device(int dev_id, uint8_t protocol, uint16_t max_pkt);
int  usb_hid_set_report_descriptor(int dev_id, const uint8_t *d, uint16_t len);
void usb_hid_unregister_device(int dev_id);
void usb_hid_on_report(int dev_id, const uint8_t *data, uint16_t len);

#endif
