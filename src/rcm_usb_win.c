#ifdef _WIN32

#include "rcm_usb.h"

#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct rcm_usb_device {
    HANDLE handle;
    int    current_buffer;
};

static char last_error[160] = "";

typedef BOOL (WINAPI *p_LstK_Init_t)(HANDLE *DeviceList, int Flags);
typedef BOOL (WINAPI *p_LstK_Free_t)(HANDLE DeviceList);
typedef BOOL (WINAPI *p_LstK_FindByVidPid_t)(HANDLE DeviceList, int Vid, int Pid, HANDLE *DeviceInfo);
typedef BOOL (WINAPI *p_UsbK_Init_t)(HANDLE *InterfaceHandle, HANDLE DevInfo);
typedef BOOL (WINAPI *p_UsbK_Free_t)(HANDLE InterfaceHandle);
typedef BOOL (WINAPI *p_UsbK_ReadPipe_t)(HANDLE InterfaceHandle, UCHAR PipeID,
    PUCHAR Buffer, ULONG BufferLength, PULONG LengthTransferred, LPOVERLAPPED Overlapped);
typedef BOOL (WINAPI *p_UsbK_WritePipe_t)(HANDLE InterfaceHandle, UCHAR PipeID,
    PUCHAR Buffer, ULONG BufferLength, PULONG LengthTransferred, LPOVERLAPPED Overlapped);
typedef BOOL (WINAPI *p_UsbK_GetProperty_t)(HANDLE InterfaceHandle, int PropertyType,
    PULONG PropertySize, PUCHAR Value, PULONG LengthTransferred);
typedef BOOL (WINAPI *p_UsbK_SetPipePolicy_t)(HANDLE InterfaceHandle, UCHAR PipeID,
    ULONG PolicyType, ULONG ValueLength, PULONG Value);

static p_LstK_Init_t           p_LstK_Init;
static p_LstK_Free_t           p_LstK_Free;
static p_LstK_FindByVidPid_t   p_LstK_FindByVidPid;
static p_UsbK_Init_t           p_UsbK_Init;
static p_UsbK_Free_t           p_UsbK_Free;
static p_UsbK_ReadPipe_t       p_UsbK_ReadPipe;
static p_UsbK_WritePipe_t      p_UsbK_WritePipe;
static p_UsbK_GetProperty_t    p_UsbK_GetProperty;
static p_UsbK_SetPipePolicy_t  p_UsbK_SetPipePolicy;

static INIT_ONCE   s_once   = INIT_ONCE_STATIC_INIT;
static bool        s_loaded = false;
static char        s_load_err[256] = "";

static BOOL CALLBACK do_load(PINIT_ONCE once, PVOID param, PVOID *ctx)
{
    (void)once; (void)param; (void)ctx;

    HMODULE mod = LoadLibraryA("libusbK.dll");
    if (!mod) {
        snprintf(s_load_err, sizeof(s_load_err),
            "libusbK.dll not found (error %lu).\n"
            "Install the libusbK driver via Zadig (select libusbK, not WinUSB).",
            (unsigned long)GetLastError());
        return TRUE;
    }

#define RESOLVE(name) \
    do { \
        p_##name = (p_##name##_t)(void *)GetProcAddress(mod, #name); \
        if (!p_##name) { \
            snprintf(s_load_err, sizeof(s_load_err), \
                "Symbol \"%s\" missing from libusbK.dll.", #name); \
            return TRUE; \
        } \
    } while (0)

    RESOLVE(LstK_Init);
    RESOLVE(LstK_Free);
    RESOLVE(LstK_FindByVidPid);
    RESOLVE(UsbK_Init);
    RESOLVE(UsbK_Free);
    RESOLVE(UsbK_ReadPipe);
    RESOLVE(UsbK_WritePipe);
    RESOLVE(UsbK_GetProperty);
    RESOLVE(UsbK_SetPipePolicy);

#undef RESOLVE

    s_loaded = true;
    return TRUE;
}

static bool ensure_loaded(char *err, size_t errlen)
{
    InitOnceExecuteOnce(&s_once, do_load, NULL, NULL);
    if (!s_loaded && err && errlen) snprintf(err, errlen, "%s", s_load_err);
    return s_loaded;
}

int rcm_usb_is_present(void)
{
    if (!ensure_loaded(NULL, 0)) return 0;

    HANDLE list = NULL;
    if (!p_LstK_Init(&list, 0)) return 0;

    HANDLE devInfo = NULL;
    BOOL found = p_LstK_FindByVidPid(list, RCM_VENDOR_ID, RCM_PRODUCT_ID, &devInfo);
    p_LstK_Free(list);
    return found ? 1 : 0;
}

rcm_usb_device_t *rcm_usb_open(char *err, size_t errlen)
{
    if (err && errlen) err[0] = '\0';

    if (!ensure_loaded(err, errlen))
        return NULL;

    HANDLE list = NULL;
    if (!p_LstK_Init(&list, 0)) {
        if (err) snprintf(err, errlen, "USB enumeration failed (error %lu)",
            (unsigned long)GetLastError());
        return NULL;
    }

    HANDLE devInfo = NULL;
    BOOL found = p_LstK_FindByVidPid(list, RCM_VENDOR_ID, RCM_PRODUCT_ID, &devInfo);
    p_LstK_Free(list);

    if (!found || !devInfo)
        return NULL;

    HANDLE handle = NULL;
    if (!p_UsbK_Init(&handle, devInfo)) {
        if (err) snprintf(err, errlen,
            "Device found but could not be opened.\n"
            "OmniRCM requires the libusbK driver (not WinUSB).\n"
            "Run Zadig, select the APX device, choose libusbK, and click Install.");
        return NULL;
    }

    rcm_usb_device_t *dev = calloc(1, sizeof(*dev));
    if (!dev) {
        if (err) snprintf(err, errlen, "out of memory");
        p_UsbK_Free(handle);
        return NULL;
    }
    dev->handle = handle;
    return dev;
}

void rcm_usb_close(rcm_usb_device_t *dev)
{
    if (!dev) return;
    if (dev->handle) {
        p_UsbK_Free(dev->handle);
        dev->handle = NULL;
    }
    free(dev);
}

int rcm_usb_read(rcm_usb_device_t *dev, void *buf, int len)
{
    ULONG got = 0;
    if (!p_UsbK_ReadPipe(dev->handle, RCM_EP_IN, (PUCHAR)buf, (ULONG)len, &got, NULL)
        || (int)got != len) {
        snprintf(last_error, sizeof(last_error),
            "UsbK_ReadPipe failed (error %lu) (%d/%d bytes)",
            (unsigned long)GetLastError(), (int)got, len);
        return -1;
    }
    return (int)got;
}

int rcm_usb_write_block(rcm_usb_device_t *dev, const void *buf, int len)
{
    dev->current_buffer = 1 - dev->current_buffer;

    ULONG sent = 0;
    if (!p_UsbK_WritePipe(dev->handle, RCM_EP_OUT, (PUCHAR)(uintptr_t)buf, (ULONG)len, &sent, NULL)) {
        unsigned long gle = (unsigned long)GetLastError();
        snprintf(last_error, sizeof(last_error),
            "UsbK_WritePipe failed (error %lu) (%d/%d bytes)", gle, (int)sent, len);
        return (gle == 121) ? -2 : -1;
    }
    return (int)sent;
}

const char *rcm_usb_last_error(void)
{
    return last_error;
}

int rcm_usb_switch_to_high_buffer(rcm_usb_device_t *dev)
{
    if (dev->current_buffer == 1) return 1;
    unsigned char zero_block[0x1000];
    memset(zero_block, 0, sizeof(zero_block));
    return rcm_usb_write_block(dev, zero_block, sizeof(zero_block)) >= 0;
}

bool rcm_usb_set_write_timeout(rcm_usb_device_t *dev, unsigned ms)
{
    const ULONG PIPE_TRANSFER_TIMEOUT = 0x03;
    ULONG value = (ULONG)ms;
    return p_UsbK_SetPipePolicy(dev->handle, RCM_EP_OUT, PIPE_TRANSFER_TIMEOUT,
        sizeof(value), &value) ? true : false;
}

rcm_usb_controller_t rcm_usb_probe_controller_type(void)
{
    return RCM_USB_CONTROLLER_UNKNOWN;
}

int rcm_usb_control_read(rcm_usb_device_t *dev,
    uint8_t bmRequestType, uint8_t bRequest,
    uint16_t wValue, uint16_t wIndex,
    void *buf, uint16_t wLength, unsigned timeout_ms)
{
    (void)bmRequestType; (void)bRequest;
    (void)wValue; (void)wIndex;
    (void)buf; (void)wLength; (void)timeout_ms;

    ULONG size = (ULONG)sizeof(HANDLE);
    unsigned char handle_bytes[sizeof(HANDLE)];
    memset(handle_bytes, 0, sizeof(handle_bytes));
    ULONG got = 0;
    if (!p_UsbK_GetProperty(dev->handle, 0, &size, handle_bytes, &got)) {
        snprintf(last_error, sizeof(last_error),
            "Smash: UsbK_GetProperty failed (error %lu)",
            (unsigned long)GetLastError());
        return RCM_USB_ERROR_SMASH_UNKNOWN;
    }

    HANDLE master_handle;
    memcpy(&master_handle, handle_bytes, sizeof(master_handle));

    if (master_handle == NULL || master_handle == INVALID_HANDLE_VALUE) {
        snprintf(last_error, sizeof(last_error), "Smash: could not get raw device handle");
        return RCM_USB_ERROR_SMASH_UNKNOWN;
    }

    const ULONG req_size = 24;
    unsigned char req[24];
    memset(req, 0, sizeof(req));
    { ULONG v = 1000; memcpy(req + 0, &v, sizeof(v)); }
    { ULONG v = 2;    memcpy(req + 4, &v, sizeof(v)); }

    const ULONG smash_len = 0x7000;
    unsigned char smash_buf[0x7000];

    const DWORD ioctl_code = 0x0022201C;
    const unsigned long ERROR_SEM_TIMEOUT_        = 121;
    const unsigned long ERROR_GEN_FAILURE_         = 31;
    const unsigned long ERROR_DEVICE_NOT_CONNECTED_ = 1167;

    DWORD bytes_returned = 0;
    BOOL result = DeviceIoControl(master_handle, ioctl_code,
        req, req_size, smash_buf, smash_len, &bytes_returned, NULL);

    if (!result) {
        unsigned long err = (unsigned long)GetLastError();
        snprintf(last_error, sizeof(last_error), "Smash: DeviceIoControl status error=%lu", err);
        if (err == ERROR_SEM_TIMEOUT_)
            return RCM_USB_ERROR_TIMEOUT;
        if (err == ERROR_GEN_FAILURE_ || err == ERROR_DEVICE_NOT_CONNECTED_)
            return RCM_USB_ERROR_NO_DEVICE;
        return RCM_USB_ERROR_SMASH_UNKNOWN;
    }
    return 0;
}

#endif
