#ifndef SETTINGS_H
#define SETTINGS_H

#include <stdbool.h>
#include <stddef.h>

#define SETTINGS_MAX_FAVORITES  16
#define SETTINGS_MAX_SOURCES    16
#define SETTINGS_PATH_LEN       1024
#define SETTINGS_NAME_LEN       64
#define SETTINGS_KEY_LEN        96
#define SETTINGS_REPO_LEN       96
#define SETTINGS_ASSET_LEN      96

typedef struct {
    char name[SETTINGS_NAME_LEN];
    char path[SETTINGS_PATH_LEN];
} favorite_t;

typedef struct {
    char name[SETTINGS_NAME_LEN];
    char repo[SETTINGS_REPO_LEN];
    char asset_match[SETTINGS_ASSET_LEN];
    bool is_zip;
    char zip_inner_pattern[SETTINGS_ASSET_LEN];
} payload_source_t;

typedef struct {
    bool   auto_inject;
    bool   launch_on_boot;
    char   last_payload_key[SETTINGS_KEY_LEN];
    char   last_custom_path[SETTINGS_PATH_LEN];
    char   update_repo[SETTINGS_REPO_LEN];

    favorite_t favorites[SETTINGS_MAX_FAVORITES];
    int    num_favorites;

    payload_source_t sources[SETTINGS_MAX_SOURCES];
    int    num_sources;
} settings_t;

const char *settings_config_dir(void);

void settings_load(settings_t *s);
void settings_save(const settings_t *s);

bool settings_add_favorite(settings_t *s, const char *name, const char *path);
void settings_remove_favorite(settings_t *s, int idx);

bool settings_add_source(settings_t *s, const payload_source_t *src);
void settings_remove_source(settings_t *s, int idx);

#endif
