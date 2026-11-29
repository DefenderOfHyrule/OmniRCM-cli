#ifndef EHCI_PATCH_H
#define EHCI_PATCH_H

#include "rcm_inject.h"
#include <stdbool.h>

bool ehci_patch_supported(void);

const char *ehci_patch_script_path(void);

int ehci_patch_run(const char *password, rcm_log_fn log, void *log_ctx);

#endif
