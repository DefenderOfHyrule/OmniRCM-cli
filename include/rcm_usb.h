#ifndef RCM_USB_H
#define RCM_USB_H

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

#define RCM_VENDOR_ID  0x0955
#define RCM_PRODUCT_ID 0x7321

#define RCM_EP_OUT 0x01
#define RCM_EP_IN  0x81

#define RCM_USB_SUCCESS         0
#define RCM_USB_ERROR_IO       -1
#define RCM_USB_ERROR_NO_DEVICE -4
#define RCM_USB_ERROR_TIMEOUT  -7
#define RCM_USB_ERROR_PIPE     -9

#define RCM_USB_ERROR_SMASH_UNKNOWN -100

typedef enum {
    RCM_USB_CONTROLLER_UNKNOWN = 0,
    RCM_USB_CONTROLLER_EHCI_USB2,
    RCM_USB_CONTROLLER_XHCI_USB3,
} rcm_usb_controller_t;

typedef struct rcm_usb_device rcm_usb_device_t;

int rcm_usb_is_present(void);

rcm_usb_device_t *rcm_usb_open(char *err, size_t errlen);

void rcm_usb_close(rcm_usb_device_t *dev);

rcm_usb_controller_t rcm_usb_probe_controller_type(void);

int rcm_usb_read(rcm_usb_device_t *dev, void *buf, int len);

int rcm_usb_write_block(rcm_usb_device_t *dev, const void *buf, int len);

int rcm_usb_switch_to_high_buffer(rcm_usb_device_t *dev);

bool rcm_usb_set_write_timeout(rcm_usb_device_t *dev, unsigned ms);

const char *rcm_usb_last_error(void);

int rcm_usb_control_read(rcm_usb_device_t *dev,
    uint8_t bmRequestType, uint8_t bRequest,
    uint16_t wValue, uint16_t wIndex,
    void *buf, uint16_t wLength, unsigned timeout_ms);

#endif
