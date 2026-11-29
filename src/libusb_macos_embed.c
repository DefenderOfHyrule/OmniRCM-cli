#ifdef __APPLE__

#include "libusb_macos_embed.h"
#include <libusb.h>

#include <dlfcn.h>
#include <errno.h>
#include <mach-o/dyld.h>
#include <mach-o/getsect.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

__typeof__(libusb_init)                          *p_libusb_init;
__typeof__(libusb_exit)                           *p_libusb_exit;
__typeof__(libusb_get_device_list)                *p_libusb_get_device_list;
__typeof__(libusb_free_device_list)               *p_libusb_free_device_list;
__typeof__(libusb_get_device_descriptor)          *p_libusb_get_device_descriptor;
__typeof__(libusb_open)                           *p_libusb_open;
__typeof__(libusb_close)                          *p_libusb_close;
__typeof__(libusb_set_auto_detach_kernel_driver)  *p_libusb_set_auto_detach_kernel_driver;
__typeof__(libusb_claim_interface)                *p_libusb_claim_interface;
__typeof__(libusb_release_interface)              *p_libusb_release_interface;
__typeof__(libusb_clear_halt)                     *p_libusb_clear_halt;
__typeof__(libusb_bulk_transfer)                  *p_libusb_bulk_transfer;
__typeof__(libusb_control_transfer)               *p_libusb_control_transfer;
__typeof__(libusb_error_name)                     *p_libusb_error_name;

static pthread_once_t s_once     = PTHREAD_ONCE_INIT;
static bool           s_loaded   = false;
static char           s_err[256] = { 0 };

static void do_load(void)
{
    const struct mach_header_64 *mh =
        (const struct mach_header_64 *)_dyld_get_image_header(0);

    unsigned long size = 0;
    const uint8_t *data = getsectiondata(mh, "__TEXT", "__libusb_dylib", &size);
    if (!data || !size) {
        snprintf(s_err, sizeof(s_err),
            "Embedded libusb not found in this binary "
            "(built without the Makefile's -sectcreate step?).");
        return;
    }

    const char *tmpdir = getenv("TMPDIR");
    if (!tmpdir || !tmpdir[0]) tmpdir = "/tmp";
    char path[512];
    snprintf(path, sizeof(path), "%s/omnircm-cli-libusb-%d.dylib", tmpdir, (int)getpid());

    FILE *f = fopen(path, "wb");
    if (!f) {
        snprintf(s_err, sizeof(s_err), "Could not create %s: %s", path, strerror(errno));
        return;
    }
    size_t written = fwrite(data, 1, (size_t)size, f);
    fclose(f);
    if (written != (size_t)size) {
        snprintf(s_err, sizeof(s_err), "Short write extracting embedded libusb to %s", path);
        remove(path);
        return;
    }
    chmod(path, S_IRUSR | S_IWUSR | S_IXUSR);

    void *handle = dlopen(path, RTLD_NOW | RTLD_LOCAL);
    remove(path);
    if (!handle) {
        snprintf(s_err, sizeof(s_err), "dlopen(embedded libusb) failed: %s", dlerror());
        return;
    }

#define RESOLVE(name) \
    do { \
        p_##name = (__typeof__(p_##name))dlsym(handle, #name); \
        if (!p_##name) { \
            snprintf(s_err, sizeof(s_err), \
                "Symbol \"%s\" missing from the embedded libusb.", #name); \
            return; \
        } \
    } while (0)

    RESOLVE(libusb_init);
    RESOLVE(libusb_exit);
    RESOLVE(libusb_get_device_list);
    RESOLVE(libusb_free_device_list);
    RESOLVE(libusb_get_device_descriptor);
    RESOLVE(libusb_open);
    RESOLVE(libusb_close);
    RESOLVE(libusb_set_auto_detach_kernel_driver);
    RESOLVE(libusb_claim_interface);
    RESOLVE(libusb_release_interface);
    RESOLVE(libusb_clear_halt);
    RESOLVE(libusb_bulk_transfer);
    RESOLVE(libusb_control_transfer);
    RESOLVE(libusb_error_name);

#undef RESOLVE

    s_loaded = true;
}

bool libusb_macos_embed_ensure_loaded(char *err, size_t errlen)
{
    pthread_once(&s_once, do_load);
    if (!s_loaded && err && errlen) snprintf(err, errlen, "%s", s_err);
    return s_loaded;
}

#endif
