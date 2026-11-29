#include "rcm_usb.h"

#include "libusb_shim.h"
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef __linux__
# include <fcntl.h>
# include <unistd.h>
# include <sys/ioctl.h>
# include <linux/usbdevice_fs.h>
# ifndef EREMOTEIO
#   define EREMOTEIO 121
# endif
#endif

struct rcm_usb_device {
    libusb_context       *ctx;
    libusb_device_handle *handle;
    int                   current_buffer;
#ifdef __linux__
    uint8_t               bus_num;
    uint8_t               dev_addr;
#endif
};

static char last_error[160] = "";

#ifdef __linux__
static int linux_smash_urb(uint8_t bus_num, uint8_t dev_addr)
{
    char path[32];
    snprintf(path, sizeof(path), "/dev/bus/usb/%03u/%03u",
             (unsigned)bus_num, (unsigned)dev_addr);

    int fd = open(path, O_RDWR);
    if (fd < 0) {
        snprintf(last_error, sizeof(last_error),
                 "Smash: open %s: %s", path, strerror(errno));
        return LIBUSB_ERROR_ACCESS;
    }

    const int SMASH_LEN  = 0x7000;
    const int SETUP_LEN  = 8;
    const int total_buf  = SETUP_LEN + SMASH_LEN;

    unsigned char *data = calloc(1, total_buf);
    if (!data) { close(fd); return LIBUSB_ERROR_NO_MEM; }

    data[0] = 0x82;
    data[1] = 0x00;

    data[6] = (uint8_t)(SMASH_LEN & 0xFF);
    data[7] = (uint8_t)(SMASH_LEN >> 8);

    struct usbdevfs_urb urb;
    memset(&urb, 0, sizeof(urb));
    urb.type          = USBDEVFS_URB_TYPE_CONTROL;
    urb.endpoint      = 0x80;
    urb.flags         = USBDEVFS_URB_SHORT_NOT_OK;
    urb.buffer        = data;
    urb.buffer_length = total_buf;

    if (ioctl(fd, USBDEVFS_SUBMITURB, &urb) != 0) {
        snprintf(last_error, sizeof(last_error),
                 "Smash: SUBMITURB: %s", strerror(errno));
        free(data); close(fd);
        return LIBUSB_ERROR_IO;
    }

    usleep(250000);

    struct usbdevfs_urb *reaped = NULL;
    int rc  = ioctl(fd, USBDEVFS_REAPURBNDELAY, &reaped);
    int ret;

    if (rc < 0) {
        int err = errno;
        if (err == EAGAIN) {

            ioctl(fd, USBDEVFS_DISCARDURB, &urb);
            usleep(40000);
            rc = ioctl(fd, USBDEVFS_REAPURBNDELAY, &reaped);
            if (rc < 0) {
                ret = (errno == ENODEV)
                    ? LIBUSB_ERROR_NO_DEVICE
                    : LIBUSB_ERROR_IO;
            } else {
                int s = urb.status, a = urb.actual_length;
                if ((s == 0 && a == 2) || s == -EPIPE || s == -EREMOTEIO)
                    ret = LIBUSB_ERROR_PIPE;
                else if (s == -ECONNRESET || s == -ENOENT)
                    ret = LIBUSB_ERROR_IO;
                else
                    ret = LIBUSB_ERROR_IO;
            }
        } else if (err == ENODEV) {
            ret = LIBUSB_ERROR_NO_DEVICE;
        } else {
            snprintf(last_error, sizeof(last_error),
                     "Smash: REAPURBNDELAY: %s", strerror(err));
            ret = LIBUSB_ERROR_IO;
        }
    } else {

        int s = urb.status, a = urb.actual_length;
        if ((s == 0 && a == 2) || s == -EPIPE || s == -EREMOTEIO)
            ret = LIBUSB_ERROR_PIPE;
        else
            ret = LIBUSB_ERROR_IO;
    }

    free(data);
    close(fd);
    return ret;
}
#endif

int rcm_usb_is_present(void)
{
    libusb_context  *ctx  = NULL;
    libusb_device  **list = NULL;
    ssize_t count;
    int found = 0, i;

#ifdef __APPLE__
    if (!libusb_macos_embed_ensure_loaded(NULL, 0))
        return 0;
#endif

    if (libusb_init(&ctx) != LIBUSB_SUCCESS)
        return 0;
    count = libusb_get_device_list(ctx, &list);
    if (count >= 0) {
        for (i = 0; i < count; i++) {
            struct libusb_device_descriptor desc;
            if (libusb_get_device_descriptor(list[i], &desc) != LIBUSB_SUCCESS)
                continue;
            if (desc.idVendor  == RCM_VENDOR_ID &&
                desc.idProduct == RCM_PRODUCT_ID) {
                found = 1;
                break;
            }
        }
        libusb_free_device_list(list, 1);
    }
    libusb_exit(ctx);
    return found;
}

rcm_usb_device_t *rcm_usb_open(char *err, size_t errlen)
{
    libusb_context       *ctx    = NULL;
    libusb_device       **list   = NULL;
    libusb_device        *target = NULL;
    libusb_device_handle *handle = NULL;
    rcm_usb_device_t     *dev    = NULL;
    ssize_t count, i;
    int rc;

    if (err && errlen) err[0] = '\0';

#ifdef __APPLE__
    if (!libusb_macos_embed_ensure_loaded(err, errlen))
        return NULL;
#endif

    if (libusb_init(&ctx) != LIBUSB_SUCCESS) {
        if (err) snprintf(err, errlen, "libusb_init failed");
        return NULL;
    }

    count = libusb_get_device_list(ctx, &list);
    if (count < 0) {
        if (err) snprintf(err, errlen, "libusb_get_device_list failed");
        goto fail_ctx;
    }
    for (i = 0; i < count; i++) {
        struct libusb_device_descriptor desc;
        if (libusb_get_device_descriptor(list[i], &desc) != LIBUSB_SUCCESS)
            continue;
        if (desc.idVendor  == RCM_VENDOR_ID &&
            desc.idProduct == RCM_PRODUCT_ID) {
            target = list[i];
            break;
        }
    }
    if (!target) {
        libusb_free_device_list(list, 1);
        libusb_exit(ctx);
        return NULL;
    }

#ifdef __linux__

    uint8_t linux_bus  = libusb_get_bus_number(target);
    uint8_t linux_addr = libusb_get_device_address(target);
#endif

    rc = libusb_open(target, &handle);
    libusb_free_device_list(list, 1);
    if (rc != LIBUSB_SUCCESS) {
        if (err) snprintf(err, errlen, "libusb_open: %s\n"
            "(Linux: are you root, or is 99-switch-rcm.rules installed?)\n"
            "(macOS: try reinstalling libusb via Homebrew)",
            libusb_error_name(rc));
        goto fail_ctx;
    }

#ifdef __FreeBSD__
    libusb_set_auto_detach_kernel_driver(handle, 0);
#else
    libusb_set_auto_detach_kernel_driver(handle, 1);
#endif

    rc = libusb_claim_interface(handle, 0);
    if (rc != LIBUSB_SUCCESS) {
        if (err) snprintf(err, errlen, "libusb_claim_interface: %s",
            libusb_error_name(rc));
        goto fail_handle;
    }

    libusb_clear_halt(handle, RCM_EP_OUT);
    libusb_clear_halt(handle, RCM_EP_IN);

    dev = calloc(1, sizeof(*dev));
    if (!dev) {
        if (err) snprintf(err, errlen, "out of memory");
        libusb_release_interface(handle, 0);
        goto fail_handle;
    }
    dev->ctx    = ctx;
    dev->handle = handle;
#ifdef __linux__
    dev->bus_num  = linux_bus;
    dev->dev_addr = linux_addr;
#endif
    return dev;

fail_handle:
    libusb_close(handle);
fail_ctx:
    libusb_exit(ctx);
    return NULL;
}

void rcm_usb_close(rcm_usb_device_t *dev)
{
    if (!dev) return;
    if (dev->handle) {
        libusb_release_interface(dev->handle, 0);
        libusb_close(dev->handle);
        dev->handle = NULL;
    }
    if (dev->ctx) {
        libusb_exit(dev->ctx);
        dev->ctx = NULL;
    }
    free(dev);
}

int rcm_usb_read(rcm_usb_device_t *dev, void *buf, int len)
{
    int transferred = 0;
    int rc = libusb_bulk_transfer(dev->handle, RCM_EP_IN,
        (unsigned char *)buf, len, &transferred, 5000);
    if (rc == LIBUSB_SUCCESS && transferred == len)
        return transferred;
    snprintf(last_error, sizeof(last_error), "%s (%d/%d bytes)",
        libusb_error_name(rc), transferred, len);
    return -1;
}

int rcm_usb_write_block(rcm_usb_device_t *dev, const void *buf, int len)
{
    int transferred = 0;
    int rc;

    dev->current_buffer = 1 - dev->current_buffer;

    rc = libusb_bulk_transfer(dev->handle, RCM_EP_OUT,
        (unsigned char *)buf, len, &transferred, 5000);
    if (rc == LIBUSB_SUCCESS)
        return transferred;

    snprintf(last_error, sizeof(last_error), "%s (%d/%d bytes)",
        libusb_error_name(rc), transferred, len);
    return (rc == LIBUSB_ERROR_NO_DEVICE) ? -2 : -1;
}

const char *rcm_usb_last_error(void)
{
    return last_error;
}

bool rcm_usb_set_write_timeout(rcm_usb_device_t *dev, unsigned ms)
{
    (void)dev; (void)ms;
    return true;
}

int rcm_usb_switch_to_high_buffer(rcm_usb_device_t *dev)
{
    if (dev->current_buffer == 1) return 1;
    unsigned char zero_block[0x1000];
    memset(zero_block, 0, sizeof(zero_block));
    return rcm_usb_write_block(dev, zero_block, sizeof(zero_block)) >= 0;
}

rcm_usb_controller_t rcm_usb_probe_controller_type(void)
{
#ifdef __linux__
    rcm_usb_controller_t result = RCM_USB_CONTROLLER_UNKNOWN;

    libusb_context *ctx = NULL;
    if (libusb_init(&ctx) != LIBUSB_SUCCESS) return RCM_USB_CONTROLLER_UNKNOWN;

    libusb_device **list = NULL;
    ssize_t count = libusb_get_device_list(ctx, &list);
    if (count < 0) { libusb_exit(ctx); return RCM_USB_CONTROLLER_UNKNOWN; }

    for (ssize_t i = 0; i < count; i++) {
        struct libusb_device_descriptor desc;
        if (libusb_get_device_descriptor(list[i], &desc) != LIBUSB_SUCCESS)
            continue;
        if (desc.idVendor != RCM_VENDOR_ID || desc.idProduct != RCM_PRODUCT_ID)
            continue;

        uint8_t bus = libusb_get_bus_number(list[i]);
        char path[64];
        snprintf(path, sizeof(path), "/sys/bus/usb/devices/usb%u/product", (unsigned)bus);

        FILE *f = fopen(path, "r");
        if (f) {
            char buf[128] = { 0 };
            if (fgets(buf, sizeof(buf), f)) {
                if (strstr(buf, "xHCI"))      result = RCM_USB_CONTROLLER_XHCI_USB3;
                else if (strstr(buf, "EHCI")) result = RCM_USB_CONTROLLER_EHCI_USB2;
            }
            fclose(f);
        }
        break;
    }

    libusb_free_device_list(list, 1);
    libusb_exit(ctx);
    return result;
#else
    return RCM_USB_CONTROLLER_UNKNOWN;
#endif
}

int rcm_usb_control_read(rcm_usb_device_t *dev,
    uint8_t bmRequestType, uint8_t bRequest,
    uint16_t wValue, uint16_t wIndex,
    void *buf, uint16_t wLength, unsigned timeout_ms)
{
#ifdef __linux__

    (void)bmRequestType; (void)bRequest;
    (void)wValue; (void)wIndex;
    (void)buf; (void)wLength; (void)timeout_ms;
    return linux_smash_urb(dev->bus_num, dev->dev_addr);
#else
    return libusb_control_transfer(dev->handle, bmRequestType, bRequest,
        wValue, wIndex, buf, wLength, timeout_ms);
#endif
}
