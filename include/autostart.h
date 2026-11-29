#ifndef AUTOSTART_H
#define AUTOSTART_H

#include <stdbool.h>
#include <stddef.h>

bool autostart_set(bool enable, char *err, size_t errlen);
bool autostart_is_enabled(void);

#ifdef _WIN32
int autostart_create_task_elevated(void);
int autostart_remove_task_elevated(void);
#endif

#endif
