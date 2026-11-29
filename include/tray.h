#ifndef TRAY_H
#define TRAY_H

#ifdef _WIN32

#include <stdbool.h>

typedef struct {
    const char *app_name;
    unsigned    icon_rgb;

    void (*on_tui_start)(void);

    void (*on_tui_exit)(void);

    void (*on_quit)(void);
} tray_config_t;

bool tray_single_instance(const char *name);

bool tray_start(const tray_config_t *cfg);

void tray_stop(void);

void tray_detach_console_if_owned(void);

#endif
#endif
