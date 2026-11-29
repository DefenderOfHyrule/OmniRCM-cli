#include "settings.h"
#include "compat_win.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#ifdef __APPLE__
#  include <sysdir.h>
#endif

static char s_config_dir[SETTINGS_PATH_LEN] = { 0 };

static void mkdir_p(const char *path)
{
    char buf[SETTINGS_PATH_LEN];
    snprintf(buf, sizeof(buf), "%s", path);
    for (char *p = buf + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            mkdir(buf, 0755);
            *p = '/';
        }
    }
    mkdir(buf, 0755);
}

const char *settings_config_dir(void)
{
    if (s_config_dir[0]) return s_config_dir;

#ifdef _WIN32
    const char *appdata = getenv("APPDATA");
    if (!appdata || !appdata[0]) appdata = ".";
    snprintf(s_config_dir, sizeof(s_config_dir), "%s/omnircm-cli", appdata);
#elif defined(__APPLE__)

    const char *h = getenv("HOME");
    if (!h) h = "/tmp";
    snprintf(s_config_dir, sizeof(s_config_dir),
             "%s/Library/Application Support/omnircm-cli", h);
#else

    const char *xdg = getenv("XDG_CONFIG_HOME");
    if (xdg && *xdg) {
        snprintf(s_config_dir, sizeof(s_config_dir), "%s/omnircm-cli", xdg);
    } else {
        const char *h = getenv("HOME");
        if (!h) h = "/tmp";
        snprintf(s_config_dir, sizeof(s_config_dir), "%s/.config/omnircm-cli", h);
    }
#endif
    mkdir_p(s_config_dir);
    return s_config_dir;
}

static void settings_path(char *buf, size_t bufsz)
{
    snprintf(buf, bufsz, "%s/settings.json", settings_config_dir());
}

static const char *json_find_string(const char *json, const char *key,
                                    const char **end)
{
    char needle[SETTINGS_NAME_LEN + 4];
    snprintf(needle, sizeof(needle), "\"%s\"", key);
    const char *p = strstr(json, needle);
    if (!p) return NULL;
    p += strlen(needle);
    while (*p && (*p == ' ' || *p == ':' || *p == '\n' || *p == '\r')) p++;
    if (*p != '"') return NULL;
    p++;
    const char *s = p;
    while (*p && *p != '"') {
        if (*p == '\\') p++;
        if (*p) p++;
    }
    if (end) *end = p;
    return s;
}

static bool json_find_bool(const char *json, const char *key)
{
    char needle[SETTINGS_NAME_LEN + 4];
    snprintf(needle, sizeof(needle), "\"%s\"", key);
    const char *p = strstr(json, needle);
    if (!p) return false;
    p += strlen(needle);
    while (*p && (*p == ' ' || *p == ':' || *p == '\n' || *p == '\r')) p++;
    return strncmp(p, "true", 4) == 0;
}

static void json_copy_string(const char *json, const char *key,
                             char *buf, size_t bufsz)
{
    buf[0] = '\0';
    const char *end;
    const char *s = json_find_string(json, key, &end);
    if (!s) return;
    size_t len = (size_t)(end - s);
    if (len >= bufsz) len = bufsz - 1;

    size_t out = 0;
    for (size_t i = 0; i < len && out < bufsz - 1; i++) {
        if (s[i] == '\\' && i + 1 < len) {
            i++;
            buf[out++] = (s[i] == 'n') ? '\n' :
                         (s[i] == 't') ? '\t' : s[i];
        } else {
            buf[out++] = s[i];
        }
    }
    buf[out] = '\0';
}

static void json_write_string(FILE *f, const char *key, const char *val,
                              bool comma)
{
    fprintf(f, "  \"%s\": \"", key);
    for (const char *p = val; *p; p++) {
        if (*p == '"')  fputs("\\\"", f);
        else if (*p == '\\') fputs("\\\\", f);
        else if (*p == '\n') fputs("\\n", f);
        else            fputc(*p, f);
    }
    fprintf(f, "\"%s\n", comma ? "," : "");
}

static void json_write_bool(FILE *f, const char *key, bool val, bool comma)
{
    fprintf(f, "  \"%s\": %s%s\n", key, val ? "true" : "false",
            comma ? "," : "");
}

static void json_write_field(FILE *f, const char *indent, const char *key,
                             const char *val, bool comma)
{
    fprintf(f, "%s\"%s\": \"", indent, key);
    for (const char *p = val; *p; p++) {
        if (*p == '"')  fputs("\\\"", f);
        else if (*p == '\\') fputs("\\\\", f);
        else            fputc(*p, f);
    }
    fprintf(f, "\"%s\n", comma ? "," : "");
}

void settings_load(settings_t *s)
{
    memset(s, 0, sizeof(*s));

    s->auto_inject    = false;
    s->launch_on_boot = false;
    snprintf(s->last_payload_key, sizeof(s->last_payload_key), "hekate");

    char path[SETTINGS_PATH_LEN + 32];
    settings_path(path, sizeof(path));

    FILE *f = fopen(path, "r");
    if (!f) return;

    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz <= 0 || sz > 1024 * 64) { fclose(f); return; }

    char *buf = malloc((size_t)(sz + 1));
    if (!buf) { fclose(f); return; }
    size_t rd = fread(buf, 1, (size_t)sz, f);
    buf[rd] = '\0';
    fclose(f);

    s->auto_inject    = json_find_bool(buf, "auto_inject");
    s->launch_on_boot = json_find_bool(buf, "launch_on_boot");
    json_copy_string(buf, "last_payload_key",
                     s->last_payload_key, sizeof(s->last_payload_key));
    json_copy_string(buf, "last_custom_path",
                     s->last_custom_path, sizeof(s->last_custom_path));
    json_copy_string(buf, "update_repo",
                     s->update_repo, sizeof(s->update_repo));

    const char *farr = strstr(buf, "\"favorites\"");
    if (farr) {
        farr = strchr(farr, '[');
        while (farr && *farr && *farr != ']' &&
               s->num_favorites < SETTINGS_MAX_FAVORITES) {

            const char *obj = strchr(farr, '{');
            if (!obj) break;
            const char *obj_end = strchr(obj, '}');
            if (!obj_end) break;

            size_t obj_len = (size_t)(obj_end - obj) + 2;
            char *tmp = malloc(obj_len + 1);
            if (!tmp) break;
            memcpy(tmp, obj, obj_len);
            tmp[obj_len] = '\0';

            favorite_t *fav = &s->favorites[s->num_favorites];
            json_copy_string(tmp, "name", fav->name, sizeof(fav->name));
            json_copy_string(tmp, "path", fav->path, sizeof(fav->path));
            free(tmp);

            if (fav->name[0] && fav->path[0])
                s->num_favorites++;

            farr = obj_end + 1;
        }
    }

    const char *sarr = strstr(buf, "\"sources\"");
    if (sarr) {
        sarr = strchr(sarr, '[');
        while (sarr && *sarr && *sarr != ']' &&
               s->num_sources < SETTINGS_MAX_SOURCES) {

            const char *obj = strchr(sarr, '{');
            if (!obj) break;
            const char *obj_end = strchr(obj, '}');
            if (!obj_end) break;

            size_t obj_len = (size_t)(obj_end - obj) + 2;
            char *tmp = malloc(obj_len + 1);
            if (!tmp) break;
            memcpy(tmp, obj, obj_len);
            tmp[obj_len] = '\0';

            payload_source_t *src = &s->sources[s->num_sources];
            json_copy_string(tmp, "name", src->name, sizeof(src->name));
            json_copy_string(tmp, "repo", src->repo, sizeof(src->repo));
            json_copy_string(tmp, "asset_match", src->asset_match, sizeof(src->asset_match));
            json_copy_string(tmp, "zip_inner_pattern", src->zip_inner_pattern, sizeof(src->zip_inner_pattern));
            src->is_zip = json_find_bool(tmp, "is_zip");
            free(tmp);

            if (src->name[0] && src->repo[0] && src->asset_match[0]) {
                if (src->is_zip && !src->zip_inner_pattern[0])
                    snprintf(src->zip_inner_pattern, sizeof(src->zip_inner_pattern), "*.bin");
                s->num_sources++;
            }

            sarr = obj_end + 1;
        }
    }

    free(buf);
}

void settings_save(const settings_t *s)
{
    char path[SETTINGS_PATH_LEN + 32];
    settings_path(path, sizeof(path));

    FILE *f = fopen(path, "w");
    if (!f) return;

    fprintf(f, "{\n");
    json_write_bool(f,   "auto_inject",      s->auto_inject,        true);
    json_write_bool(f,   "launch_on_boot",   s->launch_on_boot,     true);
    json_write_string(f, "last_payload_key", s->last_payload_key,   true);
    json_write_string(f, "last_custom_path", s->last_custom_path,   true);
    json_write_string(f, "update_repo",      s->update_repo,        true);

    fprintf(f, "  \"favorites\": [\n");
    for (int i = 0; i < s->num_favorites; i++) {
        fprintf(f, "    {");
        fprintf(f, "\"name\": \"");
        for (const char *p = s->favorites[i].name; *p; p++) {
            if (*p == '"' || *p == '\\') fputc('\\', f);
            fputc(*p, f);
        }
        fprintf(f, "\", \"path\": \"");
        for (const char *p = s->favorites[i].path; *p; p++) {
            if (*p == '"' || *p == '\\') fputc('\\', f);
            fputc(*p, f);
        }
        fprintf(f, "\"}%s\n", (i < s->num_favorites - 1) ? "," : "");
    }
    fprintf(f, "  ],\n");

    fprintf(f, "  \"sources\": [\n");
    for (int i = 0; i < s->num_sources; i++) {
        const payload_source_t *src = &s->sources[i];
        fprintf(f, "    {\n");
        json_write_field(f, "      ", "name", src->name, true);
        json_write_field(f, "      ", "repo", src->repo, true);
        json_write_field(f, "      ", "asset_match", src->asset_match, true);
        json_write_field(f, "      ", "zip_inner_pattern", src->zip_inner_pattern, true);
        fprintf(f, "      \"is_zip\": %s\n", src->is_zip ? "true" : "false");
        fprintf(f, "    }%s\n", (i < s->num_sources - 1) ? "," : "");
    }
    fprintf(f, "  ]\n");

    fprintf(f, "}\n");
    fclose(f);
}

bool settings_add_favorite(settings_t *s, const char *name, const char *path)
{
    if (s->num_favorites >= SETTINGS_MAX_FAVORITES) return false;

    for (int i = 0; i < s->num_favorites; i++) {
        if (strcmp(s->favorites[i].path, path) == 0) {
            snprintf(s->favorites[i].name, sizeof(s->favorites[i].name),
                     "%s", name);
            return true;
        }
    }
    favorite_t *fav = &s->favorites[s->num_favorites++];
    snprintf(fav->name, sizeof(fav->name), "%s", name);
    snprintf(fav->path, sizeof(fav->path), "%s", path);
    return true;
}

void settings_remove_favorite(settings_t *s, int idx)
{
    if (idx < 0 || idx >= s->num_favorites) return;
    for (int i = idx; i < s->num_favorites - 1; i++)
        s->favorites[i] = s->favorites[i + 1];
    s->num_favorites--;
}

bool settings_add_source(settings_t *s, const payload_source_t *src)
{
    if (s->num_sources >= SETTINGS_MAX_SOURCES) return false;

    for (int i = 0; i < s->num_sources; i++) {
        if (strcasecmp(s->sources[i].name, src->name) == 0)
            return false;
    }
    s->sources[s->num_sources++] = *src;
    return true;
}

void settings_remove_source(settings_t *s, int idx)
{
    if (idx < 0 || idx >= s->num_sources) return;
    for (int i = idx; i < s->num_sources - 1; i++)
        s->sources[i] = s->sources[i + 1];
    s->num_sources--;
}
