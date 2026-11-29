#include "payload_mgr.h"
#include "compat_win.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

#ifndef _WIN32
#  include <fnmatch.h>
#  include <unistd.h>
#endif

#ifdef __APPLE__
#  include <TargetConditionals.h>
#endif

#ifndef FNM_CASEFOLD
#  define FNM_CASEFOLD 0
#endif

static char s_cache_dir[PAYLOAD_PATH_LEN2] = { 0 };

const char *payload_mgr_cache_dir(void)
{
    if (s_cache_dir[0]) return s_cache_dir;
    snprintf(s_cache_dir, sizeof(s_cache_dir),
             "%s/payloads", settings_config_dir());
    mkdir(s_cache_dir, 0755);
    return s_cache_dir;
}

static payload_entry_t s_entries[PAYLOAD_MAX_TOTAL];
static int             s_count = PAYLOAD_MAX_BUILTIN;

static void init_builtins(void)
{
    memset(&s_entries[0], 0, sizeof(payload_entry_t) * PAYLOAD_MAX_BUILTIN);

    payload_entry_t *hekate = &s_entries[0];
    snprintf(hekate->name,        sizeof(hekate->name),        "hekate");
    snprintf(hekate->cache_key,   sizeof(hekate->cache_key),   "hekate");
    snprintf(hekate->repo,        sizeof(hekate->repo),        "CTCaer/hekate");
    snprintf(hekate->asset_match, sizeof(hekate->asset_match), "hekate_ctcaer");
    hekate->is_zip = true;
    snprintf(hekate->zip_inner_pattern, sizeof(hekate->zip_inner_pattern), "hekate_ctcaer*.bin");

    payload_entry_t *fusee = &s_entries[1];
    snprintf(fusee->name,        sizeof(fusee->name),        "fusee");
    snprintf(fusee->cache_key,   sizeof(fusee->cache_key),   "fusee");
    snprintf(fusee->repo,        sizeof(fusee->repo),        "Atmosphere-NX/Atmosphere");
    snprintf(fusee->asset_match, sizeof(fusee->asset_match), "fusee.bin");
    fusee->is_zip = false;

    payload_entry_t *te = &s_entries[2];
    snprintf(te->name,        sizeof(te->name),        "TegraExplorer");
    snprintf(te->cache_key,   sizeof(te->cache_key),   "tegraexplorer");
    snprintf(te->repo,        sizeof(te->repo),        "suchmememanyskill/TegraExplorer");
    snprintf(te->asset_match, sizeof(te->asset_match), "TegraExplorer.bin");
    te->is_zip = false;
}

static void version_file(const payload_entry_t *p, char *buf, size_t sz)
{
    snprintf(buf, sz, "%s/%s.version", payload_mgr_cache_dir(), p->cache_key);
}

static void localpath_file(const payload_entry_t *p, char *buf, size_t sz)
{
    snprintf(buf, sz, "%s/%s.localpath", payload_mgr_cache_dir(), p->cache_key);
}

static void read_small_file(const char *path, char *buf, size_t sz)
{
    buf[0] = '\0';
    FILE *f = fopen(path, "r");
    if (!f) return;
    size_t n = fread(buf, 1, sz - 1, f);
    buf[n] = '\0';

    while (n > 0 && (buf[n-1] == '\n' || buf[n-1] == '\r' || buf[n-1] == ' '))
        buf[--n] = '\0';
    fclose(f);
}

static void write_small_file(const char *path, const char *content)
{
    FILE *f = fopen(path, "w");
    if (!f) return;
    fputs(content, f);
    fputc('\n', f);
    fclose(f);
}

static bool file_exists(const char *path)
{
    if (!path || !path[0]) return false;
    struct stat st;
    return stat(path, &st) == 0;
}

static void restore_from_cache(payload_entry_t *p)
{
    char vf[PAYLOAD_PATH_LEN2 + 64], lf[PAYLOAD_PATH_LEN2 + 64];
    version_file(p, vf, sizeof(vf));
    localpath_file(p, lf, sizeof(lf));

    read_small_file(vf, p->version, sizeof(p->version));

    char candidate[PAYLOAD_PATH_LEN2];
    read_small_file(lf, candidate, sizeof(candidate));
    if (candidate[0] && file_exists(candidate))
        snprintf(p->local_path, sizeof(p->local_path), "%s", candidate);
}

static void sanitize_key(const char *name, char *out, size_t outsz)
{
    static int fallback_counter = 0;
    size_t o = 0;
    for (const char *p = name; *p && o < outsz - 1; p++) {
        if (isalnum((unsigned char)*p)) out[o++] = (char)tolower((unsigned char)*p);
    }
    out[o] = '\0';
    if (o == 0) snprintf(out, outsz, "src%d", fallback_counter++);
}

void payload_mgr_set_sources(const payload_source_t *sources, int count)
{
    if (count > SETTINGS_MAX_SOURCES) count = SETTINGS_MAX_SOURCES;

    s_count = PAYLOAD_MAX_BUILTIN;
    for (int i = 0; i < count; i++) {
        payload_entry_t *e = &s_entries[PAYLOAD_MAX_BUILTIN + i];
        memset(e, 0, sizeof(*e));

        snprintf(e->name,        sizeof(e->name),        "%s", sources[i].name);
        snprintf(e->repo,        sizeof(e->repo),        "%s", sources[i].repo);
        snprintf(e->asset_match, sizeof(e->asset_match), "%s", sources[i].asset_match);
        e->is_zip = sources[i].is_zip;
        snprintf(e->zip_inner_pattern, sizeof(e->zip_inner_pattern), "%s",
                 sources[i].zip_inner_pattern[0] ? sources[i].zip_inner_pattern : "*.bin");
        e->is_custom = true;

        char key[PAYLOAD_NAME_LEN - 8];
        sanitize_key(sources[i].name, key, sizeof(key));
        snprintf(e->cache_key, sizeof(e->cache_key), "custom_%s", key);

        restore_from_cache(e);

        s_count++;
    }
}

void payload_mgr_init(void)
{
    payload_mgr_cache_dir();
    init_builtins();
    for (int i = 0; i < PAYLOAD_MAX_BUILTIN; i++)
        restore_from_cache(&s_entries[i]);
}

payload_entry_t *payload_mgr_all(void) { return s_entries; }
int payload_mgr_count(void) { return s_count; }

static const char *jfind(const char *json, const char *key, const char **end)
{
    char needle[128];
    snprintf(needle, sizeof(needle), "\"%s\"", key);
    const char *p = strstr(json, needle);
    if (!p) return NULL;
    p += strlen(needle);
    while (*p && (*p == ' ' || *p == ':' || *p == '\n' || *p == '\r')) p++;
    if (*p != '"') return NULL;
    p++;
    const char *s = p;
    while (*p && *p != '"') { if (*p == '\\') p++; if (*p) p++; }
    if (end) *end = p;
    return s;
}

static void jcopy(const char *json, const char *key, char *buf, size_t sz)
{
    buf[0] = '\0';
    const char *end;
    const char *s = jfind(json, key, &end);
    if (!s) return;
    size_t len = (size_t)(end - s);
    if (len >= sz) len = sz - 1;
    memcpy(buf, s, len);
    buf[len] = '\0';
}

static const char *curl_ssl_opts(void)
{
    static char s[128] = { 0 };
    if (s[0]) return s;
    static const char *const paths[] = {
        "/usr/local/share/certs/ca-root-nss.crt",
        "/etc/ssl/cert.pem",
        "/etc/ssl/certs/ca-certificates.crt",
        "/etc/pki/tls/certs/ca-bundle.crt",
        NULL
    };
    for (int i = 0; paths[i]; i++) {
        if (access(paths[i], R_OK) == 0) {
            snprintf(s, sizeof(s), "--cacert %s", paths[i]);
            return s;
        }
    }
    s[0] = ' '; s[1] = '\0';
    return s;
}

static bool popen_read(const char *cmd, char *buf, size_t bufsz)
{
    buf[0] = '\0';
    FILE *p = popen(cmd, "r");
    if (!p) return false;
    size_t total = 0;
    while (total < bufsz - 1) {
        size_t n = fread(buf + total, 1, bufsz - 1 - total, p);
        if (n == 0) break;
        total += n;
    }
    buf[total] = '\0';
    int rc = pclose(p);
    return rc == 0;
}

static bool curl_download(const char *url, const char *dest,
                          pmgr_log_fn log, void *ctx)
{
    char cmd[PAYLOAD_PATH_LEN2 * 2 + 256];

    snprintf(cmd, sizeof(cmd),
             "curl -sS -L --connect-timeout 10 --max-time 60 %s -A \"omnircm-cli\" -o \"%s\" \"%s\" 2>&1",
             curl_ssl_opts(), dest, url);
    char out[512];
    bool ok = popen_read(cmd, out, sizeof(out));
    if (!ok && log) {

        size_t n = strlen(out);
        while (n > 0 && (out[n-1] == '\n' || out[n-1] == '\r')) out[--n] = '\0';
        log(n ? out : "curl: download failed (unknown error)", ctx);
    }
    return ok;
}

static bool matches_wildcard_pattern(const char *name, const char *pattern)
{
    if (strchr(pattern, '*') || strchr(pattern, '?'))
        return fnmatch(pattern, name, FNM_CASEFOLD) == 0;

    size_t nlen = strlen(name), plen = strlen(pattern);
    if (plen == 0 || plen > nlen) return false;
    for (size_t i = 0; i + plen <= nlen; i++)
        if (strncasecmp(name + i, pattern, plen) == 0) return true;
    return false;
}

static bool asset_matches(const payload_entry_t *p, const char *asset_name)
{
    if (p->is_custom)
        return matches_wildcard_pattern(asset_name, p->asset_match);

    if (strcmp(p->cache_key, "hekate") == 0)
        return strncmp(asset_name, p->asset_match, strlen(p->asset_match)) == 0
               && strstr(asset_name, ".zip");

    return strcmp(asset_name, p->asset_match) == 0;
}

#ifdef _WIN32

static const char *tar_exe_path(void)
{
    static char path[PAYLOAD_PATH_LEN2] = { 0 };
    if (path[0]) return path;
    const char *root = getenv("SystemRoot");
    if (!root || !root[0]) root = getenv("windir");
    if (root && root[0])
        snprintf(path, sizeof(path), "%s\\System32\\tar.exe", root);
    else
        snprintf(path, sizeof(path), "tar");
    return path;
}

static bool unzip_extract_matching(const char *zip_path, const char *dest_dir,
                                   const char *pattern,
                                   char *out_path, size_t out_sz,
                                   char *diag, size_t diag_sz)
{
    diag[0] = '\0';
    char list_path[PAYLOAD_PATH_LEN2 + 32];
    snprintf(list_path, sizeof(list_path), "%s/.tar_listing.tmp", dest_dir);

    char cmd[PAYLOAD_PATH_LEN2 * 2 + 160];

    snprintf(cmd, sizeof(cmd), "%s -tf \"%s\" > \"%s\" 2>NUL",
             tar_exe_path(), zip_path, list_path);
    int rc = system(cmd);

    FILE *lf = fopen(list_path, "rb");
    if (!lf) {
        snprintf(diag, diag_sz,
                 "(tar's listing file was never created -- system() returned %d "
                 "for: %s)", rc, tar_exe_path());
        return false;
    }
    char listing[8192];
    size_t n = fread(listing, 1, sizeof(listing) - 1, lf);
    listing[n] = '\0';
    fclose(lf);
    remove(list_path);
    if (n == 0) {
        snprintf(diag, diag_sz,
                 "(tar produced no listing output at all -- system() returned %d "
                 "for: %s -- is %s actually present on this machine?)",
                 rc, cmd, tar_exe_path());
        return false;
    }

    char entry[256] = { 0 };

    char seen[192] = { 0 };
    int seen_count = 0;
    char *line = listing;
    while (*line) {
        char *nl = strchr(line, '\n');
        if (!nl) break;
        *nl = '\0';
        size_t l = strlen(line);
        while (l > 0 && (line[l-1] == '\r' || line[l-1] == ' ')) line[--l] = '\0';

        if (line[0]) {
            const char *bn = strrchr(line, '/');
            bn = bn ? bn + 1 : line;
            if (bn[0] && matches_wildcard_pattern(bn, pattern))
                snprintf(entry, sizeof(entry), "%s", line);
            if (seen_count < 5) {
                size_t sl = strlen(seen);
                snprintf(seen + sl, sizeof(seen) - sl, "%s%s", seen_count ? ", " : "", line);
                seen_count++;
            }
        }
        *nl = '\n';
        line = nl + 1;
    }

    if (!entry[0] && line[0]) {
        const char *bn = strrchr(line, '/');
        bn = bn ? bn + 1 : line;
        if (bn[0] && matches_wildcard_pattern(bn, pattern))
            snprintf(entry, sizeof(entry), "%s", line);
    }
    if (!entry[0]) {
        snprintf(diag, diag_sz, "(archive has %d+ entries, e.g.: %s)", seen_count, seen);
        return false;
    }

    char cmd2[PAYLOAD_PATH_LEN2 * 3 + 64];

    snprintf(cmd2, sizeof(cmd2),
             "%s -xf \"%s\" -C \"%s\" \"%s\" 2>NUL",
             tar_exe_path(), zip_path, dest_dir, entry);
    system(cmd2);

    const char *bn = strrchr(entry, '/');
    bn = bn ? bn + 1 : entry;
    snprintf(out_path, out_sz, "%s/%s", dest_dir, bn);

    char extracted[PAYLOAD_PATH_LEN2 + 320];
    snprintf(extracted, sizeof(extracted), "%s/%s", dest_dir, entry);
    if (strcmp(extracted, out_path) != 0 && file_exists(extracted)) {
        remove(out_path);
        rename(extracted, out_path);
    }
    if (!file_exists(out_path))
        snprintf(diag, diag_sz, "(matched \"%s\" in the listing but extraction "
                 "didn't produce %s)", entry, out_path);
    return file_exists(out_path);
}
#else
static bool unzip_extract_matching(const char *zip_path, const char *dest_dir,
                                   const char *pattern,
                                   char *out_path, size_t out_sz,
                                   char *diag, size_t diag_sz)
{
    diag[0] = '\0';
    (void)diag_sz;
    char cmd[PAYLOAD_PATH_LEN2 * 2 + 128];
    snprintf(cmd, sizeof(cmd), "unzip -l \"%s\" 2>/dev/null", zip_path);
    char listing[8192];
    if (!popen_read(cmd, listing, sizeof(listing))) return false;

    char entry[256] = { 0 };
    char *line = listing;
    while (*line) {
        char *nl = strchr(line, '\n');
        if (!nl) break;
        *nl = '\0';

        char *tok = line;
        char *last = NULL;
        while ((tok = strpbrk(tok, " \t"))) {
            while (*tok == ' ' || *tok == '\t') tok++;
            if (*tok) last = tok;
        }
        if (last) {
            const char *bn = strrchr(last, '/');
            bn = bn ? bn + 1 : last;
            if (bn[0] && matches_wildcard_pattern(bn, pattern))
                snprintf(entry, sizeof(entry), "%s", last);
        }
        *nl = '\n';
        line = nl + 1;
    }
    if (!entry[0]) return false;

    char cmd2[PAYLOAD_PATH_LEN2 * 3 + 64];
    snprintf(cmd2, sizeof(cmd2),
             "unzip -o -j \"%s\" \"%s\" -d \"%s\" 2>/dev/null",
             zip_path, entry, dest_dir);
    popen_read(cmd2, listing, sizeof(listing));

    const char *bn = strrchr(entry, '/');
    bn = bn ? bn + 1 : entry;
    snprintf(out_path, out_sz, "%s/%s", dest_dir, bn);
    return file_exists(out_path);
}
#endif

bool payload_mgr_fetch_all(pmgr_log_fn log, void *ctx, volatile int *cancel)
{

    {
        char probe[128];
        if (!popen_read("curl --version 2>&1", probe, sizeof(probe))) {
            if (log) log("[ERROR] curl is not available. Install curl and retry.", ctx);
            return false;
        }
    }

    const char *cdir = payload_mgr_cache_dir();

    for (int i = 0; i < s_count; i++) {
        if (cancel && *cancel) break;
        payload_entry_t *p = &s_entries[i];

        char msg[128];
        snprintf(msg, sizeof(msg), "Checking %s...", p->name);
        if (log) log(msg, ctx);

        if (!p->repo[0]) {
            if (log) log("  No repository configured, skipping.", ctx);
            continue;
        }

        char api_url[256];
        snprintf(api_url, sizeof(api_url),
                 "https://api.github.com/repos/%s/releases/latest", p->repo);
        char api_cmd[512];
        snprintf(api_cmd, sizeof(api_cmd),
                 "curl -s --connect-timeout 10 --max-time 30 %s -H \"User-Agent: omnircm-cli\" \"%s\"",
                 curl_ssl_opts(), api_url);

        char json[65536];
        if (!popen_read(api_cmd, json, sizeof(json))) {
            if (log) log("  Network error.", ctx);
            continue;
        }
        if (!strstr(json, "tag_name")) {
            if (log) log("  GitHub rate-limited, repo not found, or no response.", ctx);
            continue;
        }

        char tag[PAYLOAD_VER_LEN];
        jcopy(json, "tag_name", tag, sizeof(tag));

        const char *version = tag;
        if (*version == 'v' || *version == 'V') version++;

        if (strcmp(version, p->version) == 0 && file_exists(p->local_path)) {
            snprintf(msg, sizeof(msg), "  %s already up to date (%s).", p->name, tag);
            if (log) log(msg, ctx);
            continue;
        }

        char dl_url[512] = { 0 };
        char asset_name[256] = { 0 };
        const char *ap = json;
        while (*ap && !dl_url[0]) {
            const char *np = strstr(ap, "\"name\"");
            if (!np) break;

            char aname[256] = { 0 };
            const char *ne;
            const char *nv = jfind(np, "name", &ne);
            if (!nv) { ap = np + 6; continue; }
            size_t nlen = (size_t)(ne - nv);
            if (nlen >= sizeof(aname)) nlen = sizeof(aname) - 1;
            memcpy(aname, nv, nlen);
            aname[nlen] = '\0';

            if (asset_matches(p, aname)) {

                const char *up = strstr(np, "\"browser_download_url\"");
                if (up && (size_t)(up - np) < 4096) {
                    const char *ue;
                    const char *uv = jfind(up, "browser_download_url", &ue);
                    if (uv) {
                        size_t ulen = (size_t)(ue - uv);
                        if (ulen < sizeof(dl_url)) {
                            memcpy(dl_url, uv, ulen);
                            dl_url[ulen] = '\0';
                            snprintf(asset_name, sizeof(asset_name), "%s", aname);
                        }
                    }
                }
            }
            ap = np + 6;
        }

        if (!dl_url[0]) {
            snprintf(msg, sizeof(msg), "  No matching asset for %s.", p->name);
            if (log) log(msg, ctx);
            restore_from_cache(p);
            continue;
        }

        snprintf(msg, sizeof(msg), "  Downloading %s %s...", p->name, tag);
        if (log) log(msg, ctx);

        char tmp_path[PAYLOAD_PATH_LEN2 + 320];
        snprintf(tmp_path, sizeof(tmp_path), "%s/%s__%s", cdir,
                 p->cache_key, asset_name);

        if (!curl_download(dl_url, tmp_path, log, ctx)) {
            if (log) log("  Download failed.", ctx);
            continue;
        }

        char final_path[PAYLOAD_PATH_LEN2 + 320];
        if (p->is_zip) {

            FILE *zf = fopen(tmp_path, "rb");
            unsigned char magic[2] = { 0 };
            long zsize = -1;
            if (zf) {
                size_t got = fread(magic, 1, sizeof(magic), zf);
                fseek(zf, 0, SEEK_END);
                zsize = ftell(zf);
                fclose(zf);
                (void)got;
            }
            if (zsize < 0) {
                char m[PAYLOAD_PATH_LEN2 + 320 + 40];
                snprintf(m, sizeof(m), "  Downloaded file is missing (%s).", tmp_path);
                if (log) log(m, ctx);
                continue;
            }
            if (zsize < 22 || magic[0] != 'P' || magic[1] != 'K') {
                char m[192];
                snprintf(m, sizeof(m),
                         "  Downloaded file doesn't look like a zip (size %ld, "
                         "first bytes 0x%02X 0x%02X) -- not an extraction problem, "
                         "something served the wrong content.",
                         zsize, magic[0], magic[1]);
                if (log) log(m, ctx);
                remove(tmp_path);
                continue;
            }

            if (log) log("  Extracting...", ctx);
            const char *pattern = p->zip_inner_pattern[0] ? p->zip_inner_pattern : "*.bin";
            char diag[256] = { 0 };
            if (!unzip_extract_matching(tmp_path, cdir, pattern,
                                        final_path, sizeof(final_path),
                                        diag, sizeof(diag))) {
                char emsg[192 + sizeof(diag)];
                snprintf(emsg, sizeof(emsg),
                         "  Extraction failed (no file matching \"%s\" in archive)."
                         "%s%s", pattern, diag[0] ? " " : "", diag);
                if (log) log(emsg, ctx);
                remove(tmp_path);
                continue;
            }
            remove(tmp_path);
        } else {
            snprintf(final_path, sizeof(final_path), "%s", tmp_path);
        }

        snprintf(p->version, sizeof(p->version), "%s", version);
        strncpy(p->local_path, final_path, sizeof(p->local_path) - 1);
        p->local_path[sizeof(p->local_path) - 1] = '\0';

        char vf[PAYLOAD_PATH_LEN2 + 64], lf[PAYLOAD_PATH_LEN2 + 64];
        version_file(p, vf, sizeof(vf));
        localpath_file(p, lf, sizeof(lf));
        write_small_file(vf, version);
        write_small_file(lf, final_path);

        snprintf(msg, sizeof(msg), "  %s %s ready.", p->name, tag);
        if (log) log(msg, ctx);
    }
    return true;
}

payload_type_t payload_detect_type(const char *path)
{
    if (!path || !path[0]) return PTYPE_GENERIC;
    FILE *f = fopen(path, "rb");
    if (!f) return PTYPE_GENERIC;

    unsigned char hdr[0x20000];
    size_t n = fread(hdr, 1, sizeof(hdr), f);
    fclose(f);
    if (n < 4) return PTYPE_GENERIC;

    if (hdr[0] == 0xDF && hdr[1] == 0xF0 &&
        hdr[2] == 0x2F && hdr[3] == 0xE3)
        return PTYPE_FUSEE;

    if (hdr[0] == 0x08 && hdr[1] == 0x00 &&
        hdr[2] == 0x4F && hdr[3] == 0xE2) {
        const char *marker = "switchbrew";
        size_t mlen = strlen(marker), lim = n < 0x500 ? n : 0x500;
        for (size_t i = 0; i + mlen <= lim; i++) {
            if (memcmp(hdr + i, marker, mlen) == 0)
                return PTYPE_HEKATE;
        }
    }

    const char *te = "println";
    size_t telen = strlen(te);
    for (size_t i = 0; i + telen <= n; i++) {
        if (memcmp(hdr + i, te, telen) == 0)
            return PTYPE_TEGRAEXPLORER;
    }

    return PTYPE_GENERIC;
}

const char *payload_type_badge(payload_type_t t)
{
    switch (t) {
    case PTYPE_FUSEE:         return "Atmosphere/fusee";
    case PTYPE_HEKATE:        return "hekate";
    case PTYPE_TEGRAEXPLORER: return "TegraExplorer";
    default:                  return "Generic payload";
    }
}
