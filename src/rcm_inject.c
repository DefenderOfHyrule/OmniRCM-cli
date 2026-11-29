#include "rcm_inject.h"
#include "rcm_usb.h"
#include "rcm_payload.h"

#include <errno.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void do_log(rcm_log_fn log, void *ctx, const char *fmt, ...)
{
    if (!log) return;
    char line[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    log(line, ctx);
}

static int ends_with(const char *s, const char *suffix)
{
    size_t ls = strlen(s), lsuf = strlen(suffix);
    if (lsuf > ls) return 0;
    return strcmp(s + (ls - lsuf), suffix) == 0;
}

static void hex_encode(const unsigned char *buf, size_t len, char *out, size_t outlen)
{
    static const char *hex = "0123456789ABCDEF";
    size_t n = len * 2 < outlen - 1 ? len : (outlen - 1) / 2;
    for (size_t i = 0; i < n; i++) {
        out[i * 2]     = hex[(buf[i] >> 4) & 0xF];
        out[i * 2 + 1] = hex[buf[i] & 0xF];
    }
    out[n * 2] = '\0';
}

static rcm_injection_result_t fail(rcm_result_t status, const char *msg)
{
    rcm_injection_result_t r;
    memset(&r, 0, sizeof(r));
    r.status = status;
    if (msg) snprintf(r.message, sizeof(r.message), "%s", msg);
    return r;
}

static rcm_injection_result_t mark_ehci(rcm_injection_result_t r, int is_ehci)
{
    r.controller_is_ehci = is_ehci;
    return r;
}

const char *rcm_result_headline(const rcm_injection_result_t *r)
{
    switch (r->status) {
    case RCM_RESULT_SUCCESS:              return "Injection successful";
    case RCM_RESULT_PATCHED_V1:           return "Patched V1 console";
    case RCM_RESULT_PATCHED_V2:           return "V2/Mariko console";
    case RCM_RESULT_CANCELLED:            return "Cancelled";
    case RCM_RESULT_DEVICE_NOT_FOUND:     return "No RCM device found";
    case RCM_RESULT_READ_ID_FAILED:       return "Failed to read device ID";
    case RCM_RESULT_PAYLOAD_BUILD_FAILED: return "Failed to build payload";
    default:                              return "Injection failed";
    }
}

const char *rcm_result_detail(const rcm_injection_result_t *r)
{
    switch (r->status) {
    case RCM_RESULT_SUCCESS:
        return "The payload was sent successfully. The Switch should now be booted into "
               "the selected payload. You may disconnect the USB cable and continue to "
               "follow the guide.";
    case RCM_RESULT_PATCHED_V1:
        return "This console has an updated bootROM and cannot be exploited via RCM.";
    case RCM_RESULT_PATCHED_V2:
        return "This is a Mariko (V2) console. The fusee-gelee exploit does not apply "
               "to this hardware revision.";
    case RCM_RESULT_CANCELLED:
        return "";
    default:
        return r->message[0] ? r->message :
               "An error occurred during injection. Check the log for details.";
    }
}

const char *rcm_result_summary(const rcm_injection_result_t *r)
{
    static char buf[512];
    const char *headline = rcm_result_headline(r);
    const char *detail   = rcm_result_detail(r);

    if (r->status == RCM_RESULT_SUCCESS) {
        snprintf(buf, sizeof(buf), "%s (device ID: %s). %s", headline, r->device_id, detail);
    } else if (detail[0]) {
        snprintf(buf, sizeof(buf), "%s: %s", headline, detail);
    } else {
        snprintf(buf, sizeof(buf), "%s.", headline);
    }
    return buf;
}

static int cancelled(volatile int *cancel_flag)
{
    return cancel_flag && *cancel_flag;
}

rcm_injection_result_t rcm_inject(const char *payload_path,
    rcm_log_fn log, void *log_ctx, volatile int *cancel_flag)
{
    FILE *f = fopen(payload_path, "rb");
    if (!f) {
        char msg[300];
        snprintf(msg, sizeof(msg), "Cannot read file: %s", strerror(errno));
        return fail(RCM_RESULT_PAYLOAD_BUILD_FAILED, msg);
    }
    fseek(f, 0, SEEK_END);
    long user_len = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (user_len < 0) {
        fclose(f);
        return fail(RCM_RESULT_PAYLOAD_BUILD_FAILED, "Cannot determine file size");
    }
    unsigned char *user_payload = malloc((size_t)user_len);
    if (!user_payload) {
        fclose(f);
        return fail(RCM_RESULT_PAYLOAD_BUILD_FAILED, "out of memory");
    }
    size_t read_bytes = fread(user_payload, 1, (size_t)user_len, f);
    fclose(f);
    if (read_bytes != (size_t)user_len) {
        free(user_payload);
        return fail(RCM_RESULT_PAYLOAD_BUILD_FAILED, "Short read while loading payload");
    }

    do_log(log, log_ctx, "Loaded: %ld bytes", user_len);

    if (cancelled(cancel_flag)) { free(user_payload); return fail(RCM_RESULT_CANCELLED, NULL); }

    char build_err[256];
    size_t buf_len = 0;
    uint8_t *buf = rcm_payload_build(user_payload, (size_t)user_len, &buf_len, build_err, sizeof(build_err));
    free(user_payload);
    if (!buf) return fail(RCM_RESULT_PAYLOAD_BUILD_FAILED, build_err);

    int blocks = (int)(buf_len / 0x1000);
    do_log(log, log_ctx, "Buffer built: %zu bytes in %d blocks", buf_len, blocks);

    if (cancelled(cancel_flag)) { free(buf); return fail(RCM_RESULT_CANCELLED, NULL); }

    do_log(log, log_ctx, "Opening RCM device...");
    char open_err[256];
    rcm_usb_device_t *dev = rcm_usb_open(open_err, sizeof(open_err));
    if (!dev) {
        free(buf);
        return fail(RCM_RESULT_DEVICE_NOT_FOUND, open_err[0] ? open_err : NULL);
    }

    int is_ehci = (rcm_usb_probe_controller_type() == RCM_USB_CONTROLLER_EHCI_USB2);
    if (is_ehci) {
        do_log(log, log_ctx, "Warning: this RCM device is behind a USB 2.0 (EHCI) controller.");
        do_log(log, log_ctx, "  The final injection step needs a ~28KB control transfer, but");
        do_log(log, log_ctx, "  Linux's EHCI driver caps those at 16KB, so it will likely");
        do_log(log, log_ctx, "  fail here. Use a USB 3.0 port, or apply the EHCI patch first.");
    }

    if (cancelled(cancel_flag)) {
        rcm_usb_close(dev); free(buf);
        rcm_injection_result_t r = fail(RCM_RESULT_CANCELLED, NULL);
        r.controller_is_ehci = is_ehci;
        return r;
    }

    unsigned char id_buf[0x10];
    if (rcm_usb_read(dev, id_buf, sizeof(id_buf)) < 0) {
        char msg[300];
        snprintf(msg, sizeof(msg), "Failed to read device ID: %s", rcm_usb_last_error());
        rcm_usb_close(dev);
        free(buf);
        return mark_ehci(fail(RCM_RESULT_READ_ID_FAILED, msg), is_ehci);
    }
    char id_hex[64];
    hex_encode(id_buf, sizeof(id_buf), id_hex, sizeof(id_hex));
    do_log(log, log_ctx, "Device ID: %s", id_hex);

    if (cancelled(cancel_flag)) {
        rcm_usb_close(dev); free(buf);
        return mark_ehci(fail(RCM_RESULT_CANCELLED, NULL), is_ehci);
    }

    if (ends_with(id_hex, "2101D0")) {
        do_log(log, log_ctx, "This device ID identifies as a Mariko (T214) console.");
        rcm_usb_close(dev);
        free(buf);
        rcm_injection_result_t r = fail(RCM_RESULT_PATCHED_V2, NULL);
        snprintf(r.device_id, sizeof(r.device_id), "%s", id_hex);
        return mark_ehci(r, is_ehci);
    }

    do_log(log, log_ctx, "Sending payload (%d blocks)...", blocks);

    rcm_usb_set_write_timeout(dev, 2000);

    const long mariko_stop_offset = 0x10000;

    for (int i = 0; i < blocks; i++) {
        if (cancelled(cancel_flag)) {
            rcm_usb_close(dev); free(buf);
            return mark_ehci(fail(RCM_RESULT_CANCELLED, NULL), is_ehci);
        }

        int write_result = rcm_usb_write_block(dev, buf + (i * 0x1000), 0x1000);
        if (write_result < 0) {
            rcm_usb_close(dev);
            free(buf);

            if ((long)i * 0x1000 == mariko_stop_offset) {
                rcm_injection_result_t r;
                if (ends_with(id_hex, "01101062"))
                    r = fail(RCM_RESULT_PATCHED_V1, NULL);
                else
                    r = fail(RCM_RESULT_PATCHED_V2, NULL);
                snprintf(r.device_id, sizeof(r.device_id), "%s", id_hex);
                return mark_ehci(r, is_ehci);
            }

            char msg[300];
            if (i == 0)
                snprintf(msg, sizeof(msg),
                    "First block rejected (%s); console may be patched (V1), is not in RCM, or is experiencing a USB issue.",
                    rcm_usb_last_error());
            else
                snprintf(msg, sizeof(msg),
                    "Transfer failed at block %d/%d (%d of %zu bytes sent): %s.\n"
                    "This usually means a bad USB cable, port, or hub. Try: a direct port on the PC, a shorter cable, or a different USB-A/C cable.",
                    i + 1, blocks, i * 0x1000, buf_len, rcm_usb_last_error());
            return mark_ehci(fail(RCM_RESULT_PAYLOAD_SEND_FAILED, msg), is_ehci);
        }
    }
    do_log(log, log_ctx, "Payload sent.");

    if (cancelled(cancel_flag)) {
        rcm_usb_close(dev); free(buf);
        return mark_ehci(fail(RCM_RESULT_CANCELLED, NULL), is_ehci);
    }

    if (!rcm_usb_switch_to_high_buffer(dev)) {
        char msg[300];
        snprintf(msg, sizeof(msg), "Failed to switch to high DMA buffer: %s. Try a different USB port.",
            rcm_usb_last_error());
        rcm_usb_close(dev);
        free(buf);
        return mark_ehci(fail(RCM_RESULT_SWITCH_BUFFER_FAILED, msg), is_ehci);
    }
    if (cancelled(cancel_flag)) {
        rcm_usb_close(dev); free(buf);
        return mark_ehci(fail(RCM_RESULT_CANCELLED, NULL), is_ehci);
    }

    do_log(log, log_ctx, "Smashing the stack...");

    unsigned char smash_buf[0x7000];
    int rc = rcm_usb_control_read(dev, 0x82, 0x00, 0, 0, smash_buf, sizeof(smash_buf), 500);

    rcm_usb_close(dev);
    free(buf);

    rcm_injection_result_t result;
    if (rc >= 0 || rc == RCM_USB_ERROR_PIPE) {

        result = fail(RCM_RESULT_PATCHED_V1, NULL);
#if defined(_WIN32)

    } else if (rc == RCM_USB_ERROR_TIMEOUT) {
        result = fail(RCM_RESULT_SUCCESS, NULL);
        snprintf(result.device_id, sizeof(result.device_id), "%s", id_hex);
    } else if (rc == RCM_USB_ERROR_NO_DEVICE) {

        if (ends_with(id_hex, "01101062"))
            result = fail(RCM_RESULT_PATCHED_V1, NULL);
        else
            result = fail(RCM_RESULT_PATCHED_V2, NULL);
        snprintf(result.device_id, sizeof(result.device_id), "%s", id_hex);
    } else {
        result = fail(RCM_RESULT_SMASH_ERROR, "Stack smash failed with an unexpected error.");
#elif defined(__APPLE__)
    } else if (rc == RCM_USB_ERROR_NO_DEVICE) {

        if (ends_with(id_hex, "01101062"))
            result = fail(RCM_RESULT_PATCHED_V1, NULL);
        else
            result = fail(RCM_RESULT_PATCHED_V2, NULL);
        snprintf(result.device_id, sizeof(result.device_id), "%s", id_hex);
    } else {
        result = fail(RCM_RESULT_SUCCESS, NULL);
        snprintf(result.device_id, sizeof(result.device_id), "%s", id_hex);
#else
    } else {

        result = fail(RCM_RESULT_SUCCESS, NULL);
        snprintf(result.device_id, sizeof(result.device_id), "%s", id_hex);
#endif
    }
    return mark_ehci(result, is_ehci);
}
