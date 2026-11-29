#ifndef WDI_INSTALL_H
#define WDI_INSTALL_H

#include <stdbool.h>

typedef enum {
    WDI_DEVICE_ABSENT = 0,
    WDI_DEVICE_DRIVER_OK,
    WDI_DEVICE_DRIVER_WRONG,
} wdi_device_state_t;

wdi_device_state_t wdi_install_device_state(void);

bool wdi_install_is_driver_installed(void);

int wdi_install_run(void);

#define WDI_INSTALL_SUCCESS       0
#define WDI_INSTALL_NEEDS_ADMIN  -1
#define WDI_INSTALL_NOT_FOUND    -2
#define WDI_INSTALL_OTHER        -3

bool wdi_install_is_elevated(void);

#define WDI_INSTALL_RELAUNCH_DECLINED -10
#define WDI_INSTALL_RELAUNCH_FAILED   -11
int wdi_install_relaunch_elevated_and_wait(void);

int wdi_install_last_code(void);

const char *wdi_install_error_string(int code);

#endif
