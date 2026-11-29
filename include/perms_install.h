#ifndef PERMS_INSTALL_H
#define PERMS_INSTALL_H

#include <stdbool.h>
#include <stddef.h>

typedef enum {
    PERMS_MECHANISM_NONE = 0,
    PERMS_MECHANISM_UDEV,
    PERMS_MECHANISM_DEVD,
    PERMS_MECHANISM_WDI,
} perms_mechanism_t;

perms_mechanism_t perms_mechanism(void);
const char        *perms_mechanism_name(void);

bool perms_is_installed(void);

const char *perms_write_install_script(char *err, size_t errlen);

bool perms_supports_piped_elevation(void);
bool perms_sudo_available(void);

void perms_manual_run_hint(const char *script_path, char *buf, size_t bufsz);

#define PERMS_ELEVATE_SUCCESS  0
#define PERMS_ELEVATE_FAILED   1
#define PERMS_ELEVATE_BAD_USER 2
#define PERMS_ELEVATE_NO_SUDO  127

int perms_run_elevated_script(const char *script_path, const char *password);

#endif
