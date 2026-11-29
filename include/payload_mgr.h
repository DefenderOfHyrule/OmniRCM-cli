#ifndef PAYLOAD_MGR_H
#define PAYLOAD_MGR_H

#include <stdbool.h>
#include <stddef.h>

#include "settings.h"

#define PAYLOAD_MAX_BUILTIN  3
#define PAYLOAD_MAX_TOTAL    (PAYLOAD_MAX_BUILTIN + SETTINGS_MAX_SOURCES)

#define PAYLOAD_NAME_LEN     SETTINGS_NAME_LEN
#define PAYLOAD_VER_LEN      24
#define PAYLOAD_PATH_LEN2    1024

typedef enum {
    PTYPE_GENERIC,
    PTYPE_FUSEE,
    PTYPE_HEKATE,
    PTYPE_TEGRAEXPLORER,
} payload_type_t;

typedef struct {
    char name[PAYLOAD_NAME_LEN];
    char cache_key[PAYLOAD_NAME_LEN];
    char repo[SETTINGS_REPO_LEN];
    char asset_match[SETTINGS_ASSET_LEN];
    bool is_zip;
    char zip_inner_pattern[SETTINGS_ASSET_LEN];
    bool is_custom;
    char version[PAYLOAD_VER_LEN];
    char local_path[PAYLOAD_PATH_LEN2];
} payload_entry_t;

typedef void (*pmgr_log_fn)(const char *line, void *ctx);

void payload_mgr_init(void);

void payload_mgr_set_sources(const payload_source_t *sources, int count);

payload_entry_t *payload_mgr_all(void);
int payload_mgr_count(void);

bool payload_mgr_fetch_all(pmgr_log_fn log, void *ctx, volatile int *cancel);

payload_type_t payload_detect_type(const char *path);

const char *payload_type_badge(payload_type_t t);

const char *payload_mgr_cache_dir(void);

#endif
