#include "tui.h"
#include "rcm_usb.h"
#include "rcm_inject.h"
#include "settings.h"
#include "payload_mgr.h"
#include "autostart.h"
#include "ehci_patch.h"
#include "perms_install.h"
#include "term_io.h"
#include "version.h"

#ifdef _WIN32
#include "wdi_install.h"
#endif

#include <ctype.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <time.h>
#include <sys/stat.h>

#if defined(__linux__) || defined(__FreeBSD__)
#include <sys/wait.h>
#include <fcntl.h>
#endif

#ifndef _WIN32
#include <unistd.h>
#endif

#define MIN_WIDTH  92
#define MIN_HEIGHT 28
#define MAX_WIDTH  120
#define MAX_HEIGHT 44

#define MAX_LOG_LINES  300
#define LOG_LINE_LEN   128
#define PATH_BUF_LEN   1024
#define NAME_BUF_LEN   64

typedef enum {
    MODE_NORMAL,
    MODE_PROMPT_PATH,
    MODE_PROMPT_FAV_NAME,
    MODE_INJECT,
    MODE_FETCH,
    MODE_SETTINGS,
    MODE_UDEV_PASSWORD,
    MODE_PERMS_SETUP,
    MODE_EHCI_PASSWORD,
    MODE_EHCI_SETUP,
    MODE_SOURCES,
    MODE_PROMPT_SRC_NAME,
    MODE_PROMPT_SRC_REPO,
    MODE_PROMPT_SRC_ASSET,
    MODE_PROMPT_SRC_ZIPPAT,
    MODE_ABOUT,
} ui_mode_t;

#define FG_BLACK       30
#define FG_RED         31
#define FG_GREEN       32
#define FG_YELLOW      33
#define FG_BLUE        34
#define FG_MAGENTA     35
#define FG_CYAN        36
#define FG_WHITE       37
#define FG_BR_BLACK    90
#define FG_BR_RED      91
#define FG_BR_GREEN    92
#define FG_BR_YELLOW   93
#define FG_BR_BLUE     94
#define FG_BR_WHITE    97
#define BG_BLACK       40

#define ESC            "\x1b"
#define CLEAR_SCREEN() fputs(ESC "[2J", stdout)
#define SETCOLOR(fg,bg) printf(ESC "[%d;%dm", (fg), (bg))
#define RESETCOLOR()   fputs(ESC "[0m", stdout)
#define BOLD_ON()      fputs(ESC "[1m", stdout)
#define BOLD_OFF()     fputs(ESC "[22m", stdout)
#define HIDE_CURSOR()  fputs(ESC "[?25l", stdout)
#define SHOW_CURSOR()  fputs(ESC "[?25h", stdout)
#define ALT_ON()       fputs(ESC "[?1049h", stdout)
#define ALT_OFF()      fputs(ESC "[?1049l", stdout)
#define DSG_ON()       do { putchar('\x0e'); fputs(ESC "\x29" "0", stdout); } while(0)
#define DSG_OFF()      do { putchar('\x0f'); fputs(ESC "\x29" "B", stdout); } while(0)

static int g_xoff = 0, g_yoff = 0;
static void MOVETO(int x, int y) {
    printf(ESC "[%d;%dH", y + g_yoff, x + g_xoff);
}

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;

static settings_t       g_settings;
static int              g_sel         = 0;
static char             g_custom_path[PATH_BUF_LEN] = { 0 };
static bool             g_device_present = false;
static char             g_device_id[64]  = { 0 };
static bool             g_need_redraw    = true;

static char   g_log[MAX_LOG_LINES][LOG_LINE_LEN];
static int    g_log_count = 0;

static ui_mode_t g_mode = MODE_NORMAL;

static char g_prompt_buf[PATH_BUF_LEN] = { 0 };
static int  g_prompt_len = 0;
static char g_prompt_label[64] = { 0 };
static bool g_prompt_mask = false;

static bool                 g_has_result = false;
static rcm_injection_result_t g_result;
static volatile int         g_cancel_flag = 0;

static volatile int g_fetch_cancel = 0;

static int  g_settings_cursor = 0;

static bool g_udev_installed  = true;
static int  g_udev_attempts   = 0;

#ifdef __linux__
static bool g_ehci_detected = false;
static bool g_ehci_patched  = false;
static int  g_ehci_attempts = 0;
#endif

static volatile sig_atomic_t g_resize_pending = 0;
static bool           g_should_quit = false;
static int            g_tui_w = MIN_WIDTH, g_tui_h = MIN_HEIGHT;
static bool           g_too_small = false;

static bool g_auto_fired_this_conn = false;

static payload_source_t g_src_draft;
static int               g_sources_cursor = 0;

static bool g_update_available = false;
static char g_update_version[32] = { 0 };

static const char *g_spinner[] = { "⠋","⠙","⠹","⠸","⠼","⠴","⠦","⠧","⠇","⠏" };
static int g_spin_frame = 0;

static bool file_exists(const char *p) {
    struct stat st; return p && p[0] && stat(p, &st) == 0;
}

static int sel_custom(void)   { return payload_mgr_count(); }
static int sel_fav_base(void) { return payload_mgr_count() + 1; }

static const char *selected_path(void)
{
    if (g_sel < payload_mgr_count()) {
        return payload_mgr_all()[g_sel].local_path;
    }
    if (g_sel == sel_custom()) {
        return g_custom_path;
    }
    int fidx = g_sel - sel_fav_base();
    if (fidx >= 0 && fidx < g_settings.num_favorites)
        return g_settings.favorites[fidx].path;
    return "";
}

static bool can_inject(void)
{
    const char *p = selected_path();
    return g_device_present && p && p[0] && file_exists(p);
}

static void log_append(const char *line)
{

    if (g_log_count < MAX_LOG_LINES) {
        snprintf(g_log[g_log_count++], LOG_LINE_LEN, "%s", line);
    } else {
        memmove(g_log[0], g_log[1], (size_t)(MAX_LOG_LINES - 1) * LOG_LINE_LEN);
        snprintf(g_log[MAX_LOG_LINES - 1], LOG_LINE_LEN, "%s", line);
    }
    g_need_redraw = true;
}

static void tui_log_cb(const char *line, void *ctx)
{
    (void)ctx;
    pthread_mutex_lock(&g_lock);
    log_append(line);
    pthread_mutex_unlock(&g_lock);
}

#if defined(__linux__) || defined(__FreeBSD__) || defined(_WIN32)

static char g_perms_script_path[PATH_BUF_LEN] = { 0 };

typedef struct { char password[256]; } perms_thread_arg_t;

static void *perms_install_thread(void *arg_)
{
    perms_thread_arg_t *a = arg_;
    int rc = perms_run_elevated_script(g_perms_script_path, a->password);
    memset(a->password, 0, sizeof(a->password));
    free(a);

    pthread_mutex_lock(&g_lock);
    if (rc == PERMS_ELEVATE_SUCCESS) {
        g_udev_installed = true;
        g_udev_attempts = 0;
#ifdef _WIN32
        log_append("\xe2\x9c\x93 APX driver installed.");
        log_append("  Unplug and replug the Switch (in RCM) so Windows binds it.");
#else
        char msg[96];
        snprintf(msg, sizeof(msg), "\xe2\x9c\x93 %s rule installed.", perms_mechanism_name());
        log_append(msg);
        log_append("  Log out and back in for group membership to take effect.");
        log_append("  Replug the Switch (in RCM), then run without root.");
#endif
    } else if (rc == PERMS_ELEVATE_BAD_USER) {
        g_udev_attempts = 0;
#ifdef _WIN32
        log_append("[ERROR] Could not determine driver install state.");
#else
        log_append("[ERROR] Could not tell which user to grant access to.");
        log_append("  This needs to run via sudo, or via plain su (not");
        log_append("  \"su -\"), from your normal account, not a direct");
        log_append("  root login/session.");
#endif
    } else if (rc == PERMS_ELEVATE_NO_SUDO) {
        g_udev_attempts = 0;
#ifdef _WIN32
        log_append("Could not relaunch elevated. Right-click omnircm-cli.exe and");
        log_append("choose \"Run as administrator\", then press X again.");
#else
        char hint[PATH_BUF_LEN + 64];
        perms_manual_run_hint(g_perms_script_path, hint, sizeof(hint));
        log_append("sudo was not found on this system.");
        char msg[PATH_BUF_LEN + 128];
        snprintf(msg, sizeof(msg), "Run manually as root: %s (plain su, not su -)", hint);
        log_append(msg);
#endif
    } else {
        g_udev_attempts++;
        if (g_udev_attempts < 3) {
            char msg[192];
#ifdef _WIN32
            snprintf(msg, sizeof(msg),
                     "Driver install failed (attempt %d/3): %s. Press X to retry.",
                     g_udev_attempts, wdi_install_error_string(wdi_install_last_code()));
#else
            snprintf(msg, sizeof(msg),
                     "Rejected (attempt %d/3). Press X to retry.", g_udev_attempts);
#endif
            log_append(msg);
        } else {
            g_udev_attempts = 0;
            log_append("[ERROR] Elevation failed 3 times.");
#ifdef _WIN32
            {
                char msg[192];
                snprintf(msg, sizeof(msg), "Last reason: %s",
                         wdi_install_error_string(wdi_install_last_code()));
                log_append(msg);
            }
            log_append("Or right-click omnircm-cli.exe and choose \"Run as administrator\".");
#else
            char msg[PATH_BUF_LEN + 128];
            if (perms_sudo_available()) {
                snprintf(msg, sizeof(msg), "Or run manually: sudo sh '%s'", g_perms_script_path);
            } else {
                char hint[PATH_BUF_LEN + 64];
                perms_manual_run_hint(g_perms_script_path, hint, sizeof(hint));
                snprintf(msg, sizeof(msg), "Or run manually: %s", hint);
            }
            log_append(msg);
#endif
        }
    }
    g_mode = MODE_NORMAL;
    g_need_redraw = true;
    pthread_mutex_unlock(&g_lock);
    return NULL;
}

static void start_udev_setup(const char *password)
{
    perms_thread_arg_t *a = calloc(1, sizeof(*a));
    if (!a) return;
    snprintf(a->password, sizeof(a->password), "%s", password);
    pthread_t t;
    pthread_create(&t, NULL, perms_install_thread, a);
    pthread_detach(t);
}

#endif

#ifdef __linux__

typedef struct { char password[256]; } ehci_thread_arg_t;

static void *ehci_thread(void *arg)
{
    ehci_thread_arg_t *a = (ehci_thread_arg_t *)arg;

    int exit_code = ehci_patch_run(a->password, tui_log_cb, NULL);
    memset(a->password, 0, sizeof(a->password));

    pthread_mutex_lock(&g_lock);
    if (exit_code == 0) {
        g_ehci_patched = true;
        g_ehci_attempts = 0;
        log_append("\xE2\x9C\x93 EHCI limit is in effect. Try injecting again.");
    } else if (geteuid() != 0) {
        g_ehci_attempts++;
        if (g_ehci_attempts < 3) {
            char msg[96];
            snprintf(msg, sizeof(msg),
                     "Patch did not apply (attempt %d/3). See the output above. Press E to retry.",
                     g_ehci_attempts);
            log_append(msg);
        } else {
            log_append("[ERROR] Giving up after 3 attempts.");
            log_append("  Check the output above: this is either a wrong sudo password,");
            log_append("  or a real problem (Secure Boot, missing kernel headers, etc).");
            g_ehci_attempts = 0;
        }
    } else {
        log_append("[ERROR] Patch did not apply. See the output above for why.");
        g_ehci_attempts = 0;
    }
    g_mode = MODE_NORMAL;
    g_need_redraw = true;
    pthread_mutex_unlock(&g_lock);
    free(a);
    return NULL;
}

static void start_ehci_setup(const char *password)
{
    ehci_thread_arg_t *a = calloc(1, sizeof(*a));
    if (!a) return;
    snprintf(a->password, sizeof(a->password), "%s", password);
    pthread_t t;
    pthread_create(&t, NULL, ehci_thread, a);
    pthread_detach(t);
}

#endif

static void save_selection(void)
{
    if (g_sel < payload_mgr_count()) {
        snprintf(g_settings.last_payload_key, sizeof(g_settings.last_payload_key),
                 "%s", payload_mgr_all()[g_sel].cache_key);
    } else if (g_sel == sel_custom()) {
        snprintf(g_settings.last_payload_key, sizeof(g_settings.last_payload_key),
                 "custom");
        snprintf(g_settings.last_custom_path, sizeof(g_settings.last_custom_path),
                 "%s", g_custom_path);
    } else {
        int fidx = g_sel - sel_fav_base();
        snprintf(g_settings.last_payload_key, sizeof(g_settings.last_payload_key),
                 "fav:%d", fidx);
    }
    settings_save(&g_settings);
}

static void restore_selection(void)
{
    const char *key = g_settings.last_payload_key;
    snprintf(g_custom_path, sizeof(g_custom_path), "%s",
             g_settings.last_custom_path);

    payload_entry_t *all = payload_mgr_all();
    for (int i = 0; i < payload_mgr_count(); i++) {
        if (strcmp(key, all[i].cache_key) == 0) {
            g_sel = i; return;
        }
    }
    if (strcmp(key, "custom") == 0) {
        g_sel = sel_custom(); return;
    }
    if (strncmp(key, "fav:", 4) == 0) {
        int fidx = atoi(key + 4);
        if (fidx >= 0 && fidx < g_settings.num_favorites) {
            g_sel = sel_fav_base() + fidx; return;
        }
    }

    g_sel = 0;
}

static void restore_terminal(void)
{
    term_io_restore();
    SHOW_CURSOR();
    ALT_OFF();
    fflush(stdout);
}

#ifndef _WIN32
static void sig_fatal(int s) { (void)s; restore_terminal(); _exit(1); }
static void sig_winch(int s) { (void)s; g_resize_pending = 1; }
#endif

static int setup_terminal(void)
{
    if (!term_io_setup()) return -1;
    ALT_ON(); HIDE_CURSOR(); fflush(stdout);
#ifndef _WIN32
    signal(SIGINT, sig_fatal); signal(SIGTERM, sig_fatal);
    signal(SIGWINCH, sig_winch);
#endif
    return 0;
}

static void recompute_layout(void)
{
    int cols, rows;
    term_io_get_size(&cols, &rows);
    if (cols < MIN_WIDTH || rows < MIN_HEIGHT) { g_too_small = true; return; }
    g_too_small = false;
    g_tui_w = cols > MAX_WIDTH ? MAX_WIDTH : cols;
    g_tui_h = rows > MAX_HEIGHT ? MAX_HEIGHT : rows;
    g_xoff = (cols - g_tui_w) / 2;
    g_yoff = (rows - g_tui_h) / 2;
    if (g_xoff < 0) g_xoff = 0;
    if (g_yoff < 0) g_yoff = 0;
}

#define BOX_TL   (term_io_has_line_drawing() ? 0x6C : (int)'+')
#define BOX_TR   (term_io_has_line_drawing() ? 0x6B : (int)'+')
#define BOX_BL   (term_io_has_line_drawing() ? 0x6D : (int)'+')
#define BOX_BR   (term_io_has_line_drawing() ? 0x6A : (int)'+')
#define BOX_H    (term_io_has_line_drawing() ? 0x71 : (int)'-')
#define BOX_V    (term_io_has_line_drawing() ? 0x78 : (int)'|')

static void draw_box(int x1, int y1, int x2, int y2)
{
    if (term_io_has_line_drawing()) DSG_ON();
    MOVETO(x1, y1); putchar(BOX_TL);
    for (int x = x1+1; x < x2; x++) putchar(BOX_H);
    putchar(BOX_TR);
    MOVETO(x1, y2); putchar(BOX_BL);
    for (int x = x1+1; x < x2; x++) putchar(BOX_H);
    putchar(BOX_BR);
    for (int y = y1+1; y < y2; y++) {
        MOVETO(x1, y); putchar(BOX_V);
        MOVETO(x2, y); putchar(BOX_V);
    }
    if (term_io_has_line_drawing()) DSG_OFF();
}

static void draw_hline(int y, int x1, int x2)
{
    if (term_io_has_line_drawing()) DSG_ON();
    MOVETO(x1, y);
    for (int x = x1; x <= x2; x++) putchar(BOX_H);
    if (term_io_has_line_drawing()) DSG_OFF();
}

static void pads(int x, int y, const char *s, int w)
{
    MOVETO(x, y); printf("%-*.*s", w, w, s);
}

static void puts_at(int x, int y, const char *s)
{
    MOVETO(x, y); fputs(s, stdout);
}

static int wrap_text(const char *text, int w, char out[][LOG_LINE_LEN], int max)
{
    char buf[600]; snprintf(buf, sizeof(buf), "%s", text);
    if (w > LOG_LINE_LEN-1) w = LOG_LINE_LEN-1;
    int n = 0; char *sp = NULL, *para = strtok_r(buf, "\n", &sp);
    while (para && n < max) {
        int len = (int)strlen(para), pos = 0;
        if (len == 0) { out[n][0] = '\0'; n++; }
        while (pos < len && n < max) {
            int rem = len - pos, take = rem > w ? w : rem;
            if (take < rem) { int c = take; while (c>0 && para[pos+c]!=' ') c--; if (c>0) take=c; }
            snprintf(out[n], LOG_LINE_LEN, "%.*s", take, para+pos); n++;
            pos += take; while (pos < len && para[pos]==' ') pos++;
        }
        para = strtok_r(NULL, "\n", &sp);
    }
    return n;
}

static bool version_newer(const char *tag, int cur_major, int cur_minor, int cur_micro)
{
    const char *v = tag;
    if (*v == 'v' || *v == 'V') v++;
    int maj = 0, min_ = 0, mic = 0;
    if (sscanf(v, "%d.%d.%d", &maj, &min_, &mic) < 2) return false;
    if (maj != cur_major) return maj > cur_major;
    if (min_ != cur_minor) return min_ > cur_minor;
    return mic > cur_micro;
}

static void *update_check_thread(void *arg)
{
    (void)arg;
    char repo[SETTINGS_REPO_LEN];
    pthread_mutex_lock(&g_lock);
    snprintf(repo, sizeof(repo), "%s", g_settings.update_repo);
    pthread_mutex_unlock(&g_lock);
    if (!repo[0]) return NULL;

    char cmd[256];
    snprintf(cmd, sizeof(cmd),
             "curl -s -H \"User-Agent: omnircm-cli\" "
             "\"https://api.github.com/repos/%s/releases/latest\" 2>/dev/null", repo);
    FILE *p = popen(cmd, "r");
    if (!p) return NULL;
    char json[8192] = { 0 };
    size_t n = fread(json, 1, sizeof(json) - 1, p);
    json[n] = '\0';
    pclose(p);

    const char *tagp = strstr(json, "\"tag_name\"");
    if (!tagp) return NULL;
    tagp = strchr(tagp, ':');
    if (!tagp) return NULL;
    tagp = strchr(tagp, '"');
    if (!tagp) return NULL;
    tagp++;

    char tag[32] = { 0 };
    size_t i = 0;
    while (tagp[i] && tagp[i] != '"' && i < sizeof(tag) - 1) { tag[i] = tagp[i]; i++; }
    tag[i] = '\0';
    if (!tag[0]) return NULL;

    if (version_newer(tag, OMNIRCM_CLI_VER_MAJOR, OMNIRCM_CLI_VER_MINOR, OMNIRCM_CLI_VER_MICRO)) {
        pthread_mutex_lock(&g_lock);
        snprintf(g_update_version, sizeof(g_update_version), "%s", tag);
        g_update_available = true;
        log_append("An OmniRCM-cli update is available, see About (?) for details.");
        g_need_redraw = true;
        pthread_mutex_unlock(&g_lock);
    }
    return NULL;
}

static void draw_main(void)
{
    int W = g_tui_w, H = g_tui_h;
    CLEAR_SCREEN();
    SETCOLOR(FG_BR_WHITE, BG_BLACK);

    draw_box(1, 1, W, H);

#if defined(__linux__)
    const char *title = " OmniRCM-cli (Linux) ";
#elif defined(__APPLE__)
    const char *title = " OmniRCM-cli (macOS) ";
#elif defined(__FreeBSD__)
    const char *title = " OmniRCM-cli (FreeBSD) ";
#elif defined(_WIN32)
    const char *title = " OmniRCM-cli (Windows) ";
#else
    const char *title = " OmniRCM-cli ";
#endif
    int tx = 1 + (W - 1 - (int)strlen(title)) / 2;
    BOLD_ON(); puts_at(tx, 1, title); BOLD_OFF();

    bool inj = (g_mode == MODE_INJECT), fetching = (g_mode == MODE_FETCH);
    bool perms = (g_mode == MODE_PERMS_SETUP || g_mode == MODE_EHCI_SETUP);
    MOVETO(3, 2); RESETCOLOR();
    if (inj) {
        SETCOLOR(FG_BR_BLUE, BG_BLACK);
        g_spin_frame = (g_spin_frame + 1) % 10;
        printf("%s Injecting…", g_spinner[g_spin_frame]);
    } else if (fetching) {
        SETCOLOR(FG_CYAN, BG_BLACK);
        g_spin_frame = (g_spin_frame + 1) % 10;
        printf("%s Fetching payloads…", g_spinner[g_spin_frame]);
    } else if (perms) {
        SETCOLOR(FG_CYAN, BG_BLACK);
        g_spin_frame = (g_spin_frame + 1) % 10;
#ifdef __linux__
        if (g_mode == MODE_EHCI_SETUP)
            printf("%s Applying EHCI patch…", g_spinner[g_spin_frame]);
        else
#endif
#if defined(__linux__) || defined(__FreeBSD__)
        printf("%s Installing %s rule…", g_spinner[g_spin_frame], perms_mechanism_name());
#elif defined(_WIN32)
        printf("%s Installing driver…", g_spinner[g_spin_frame]);
#else
        printf("%s Installing rule…", g_spinner[g_spin_frame]);
#endif
    } else if (g_device_present) {
        SETCOLOR(FG_BR_GREEN, BG_BLACK);
        fputs("● RCM device connected", stdout);
        if (g_device_id[0]) {
            SETCOLOR(FG_BR_BLACK, BG_BLACK);
            printf("   ID: %s", g_device_id);
        }
    } else {
        SETCOLOR(FG_BR_BLACK, BG_BLACK);
        printf("○ Waiting for RCM device…");
    }
    SETCOLOR(FG_BR_WHITE, BG_BLACK);

    {
        char ai[24];
        snprintf(ai, sizeof(ai), "%s", g_settings.auto_inject ? "Auto: ON " : "Auto: OFF");
        int ax = W - 1 - (int)strlen(ai);
        MOVETO(ax, 2);
        if (g_settings.auto_inject) SETCOLOR(FG_BR_GREEN, BG_BLACK);
        else SETCOLOR(FG_BR_BLACK, BG_BLACK);
        fputs(ai, stdout);
        SETCOLOR(FG_BR_WHITE, BG_BLACK);
    }

    draw_hline(3, 2, W-1);

    int list_y = 4;
    MOVETO(3, list_y); SETCOLOR(FG_BR_BLACK, BG_BLACK); fputs("Payloads", stdout);
    SETCOLOR(FG_BR_WHITE, BG_BLACK);

    payload_entry_t *entries = payload_mgr_all();
    int npayloads = payload_mgr_count();
    int row = list_y + 1;
    for (int i = 0; i < npayloads && row < H - 12; i++, row++) {
        bool sel = (g_sel == i);
        MOVETO(3, row);
        if (sel) { SETCOLOR(FG_BR_WHITE, BG_BLACK); BOLD_ON(); }
        else      { SETCOLOR(FG_BR_BLACK, BG_BLACK); }

        char idx_tag[8];
        if (i < 9) snprintf(idx_tag, sizeof(idx_tag), "[%d]", i + 1);
        else       snprintf(idx_tag, sizeof(idx_tag), "[ ]");

        char label[96];
        if (entries[i].version[0])
            snprintf(label, sizeof(label), "%s%s %-16s v%s",
                     sel ? "▶ " : "  ", idx_tag,
                     entries[i].name, entries[i].version);
        else
            snprintf(label, sizeof(label), "%s%s %-16s (not downloaded)",
                     sel ? "▶ " : "  ", idx_tag,
                     entries[i].name);
        pads(3, row, label, W - 6);

        if (sel && entries[i].local_path[0]) {
            payload_type_t pt = payload_detect_type(entries[i].local_path);
            char badge[48];
            snprintf(badge, sizeof(badge), " ⚡ %s", payload_type_badge(pt));
            int bx = W - 2 - (int)strlen(badge);
            SETCOLOR(FG_BR_YELLOW, BG_BLACK);
            puts_at(bx, row, badge);
            SETCOLOR(FG_BR_WHITE, BG_BLACK);
        }
        BOLD_OFF();
    }

    MOVETO(5, row); SETCOLOR(FG_BR_BLACK, BG_BLACK);
    for (int x = 5; x < W - 2; x++) putchar('-');
    SETCOLOR(FG_BR_WHITE, BG_BLACK);
    row++;

    {
        bool sel = (g_sel == sel_custom());
        MOVETO(3, row);
        if (sel) { BOLD_ON(); }
        else      { SETCOLOR(FG_BR_BLACK, BG_BLACK); }
        const char *cp = (g_mode == MODE_PROMPT_PATH) ? g_prompt_buf : g_custom_path;
        char label[PATH_BUF_LEN + 32];
        snprintf(label, sizeof(label), "%s[C] Custom: %s",
                 sel ? "▶ " : "  ",
                 (cp && cp[0]) ? cp : "(press P to set path)");
        pads(3, row, label, W - 6);

        if (sel && cp && cp[0] && file_exists(cp)) {
            payload_type_t pt = payload_detect_type(cp);
            char badge[48];
            snprintf(badge, sizeof(badge), " ⚡ %s", payload_type_badge(pt));
            int bx = W - 2 - (int)strlen(badge);
            SETCOLOR(FG_BR_YELLOW, BG_BLACK);
            puts_at(bx, row, badge);
            SETCOLOR(FG_BR_WHITE, BG_BLACK);
        }
        BOLD_OFF(); SETCOLOR(FG_BR_WHITE, BG_BLACK);
        row++;
    }

    for (int fi = 0; fi < g_settings.num_favorites && row < H - 9; fi++, row++) {
        bool sel = (g_sel == sel_fav_base() + fi);
        MOVETO(3, row);
        if (sel) { BOLD_ON(); SETCOLOR(FG_BR_WHITE, BG_BLACK); }
        else      { SETCOLOR(FG_BR_BLACK, BG_BLACK); }
        char label[160];
        snprintf(label, sizeof(label), "%s[*%d] %-14.14s  %.100s",
                 sel ? "▶ " : "  ", fi+1,
                 g_settings.favorites[fi].name,
                 g_settings.favorites[fi].path);
        pads(3, row, label, W - 6);

        if (sel && file_exists(g_settings.favorites[fi].path)) {
            payload_type_t pt = payload_detect_type(g_settings.favorites[fi].path);
            char badge[48];
            snprintf(badge, sizeof(badge), " ⚡ %s", payload_type_badge(pt));
            int bx = W - 2 - (int)strlen(badge);
            SETCOLOR(FG_BR_YELLOW, BG_BLACK);
            puts_at(bx, row, badge);
            SETCOLOR(FG_BR_WHITE, BG_BLACK);
        }
        BOLD_OFF(); SETCOLOR(FG_BR_WHITE, BG_BLACK);
    }

    draw_hline(row, 2, W-1); row++;

    SETCOLOR(FG_BR_BLACK, BG_BLACK);
    puts_at(3, row, "Log");
    SETCOLOR(FG_BR_WHITE, BG_BLACK);
    puts_at(W-9, row, "[L] Clear");
    row++;

    int footer_row = H - 1;
    int result_rows = 4;
    int result_row = footer_row - result_rows - 1;
    int log_rows = result_row - row - 1;
    if (log_rows < 3) log_rows = 3;

    int start = g_log_count > log_rows ? g_log_count - log_rows : 0;
    for (int i = 0; i < log_rows; i++) {
        int idx = start + i;
        SETCOLOR(idx < g_log_count ? FG_WHITE : FG_BR_BLACK, BG_BLACK);
        pads(3, row + i, idx < g_log_count ? g_log[idx] : "", W - 4);
    }

    draw_hline(result_row, 2, W-1);
    SETCOLOR(FG_BR_WHITE, BG_BLACK);

    if (g_has_result) {
        bool ok  = (g_result.status == RCM_RESULT_SUCCESS);
        bool pv1 = (g_result.status == RCM_RESULT_PATCHED_V1);
        bool pv2 = (g_result.status == RCM_RESULT_PATCHED_V2);
        bool cnc = (g_result.status == RCM_RESULT_CANCELLED);
        int c = ok ? FG_BR_GREEN : pv1 ? FG_BR_YELLOW : pv2 ? FG_BR_RED
              : cnc ? FG_BR_BLACK : FG_BR_RED;

        SETCOLOR(c, BG_BLACK); BOLD_ON();
        pads(3, result_row + 1, rcm_result_headline(&g_result), W - 4);
        BOLD_OFF();
        SETCOLOR(FG_BR_WHITE, BG_BLACK);

        const char *detail = rcm_result_detail(&g_result);
        char wrapped[2][LOG_LINE_LEN];
        int n = detail[0] ? wrap_text(detail, W - 4, wrapped, 2) : 0;
        for (int i = 0; i < 2; i++)
            pads(3, result_row + 2 + i, i < n ? wrapped[i] : "", W - 4);

        SETCOLOR(FG_BR_BLACK, BG_BLACK);
        if (ok && g_result.device_id[0]) {
            char idline[80];
            snprintf(idline, sizeof(idline), "Device ID: %s", g_result.device_id);
            pads(3, result_row + 4, idline, W - 4);
        } else {
            pads(3, result_row + 4, "", W - 4);
        }
        SETCOLOR(FG_BR_WHITE, BG_BLACK);
    } else {
        for (int i = 0; i < result_rows; i++)
            pads(3, result_row+1+i, "", W-4);
    }

    if (g_mode == MODE_PROMPT_PATH || g_mode == MODE_PROMPT_FAV_NAME ||
        g_mode == MODE_UDEV_PASSWORD || g_mode == MODE_EHCI_PASSWORD ||
        g_mode == MODE_PROMPT_SRC_NAME ||
        g_mode == MODE_PROMPT_SRC_REPO || g_mode == MODE_PROMPT_SRC_ASSET ||
        g_mode == MODE_PROMPT_SRC_ZIPPAT) {
        int py = H / 2;
        SETCOLOR(FG_BR_WHITE, BG_BLACK);
        pads(3, py-1, g_prompt_label, W-4);
        MOVETO(3, py);
        if (g_prompt_mask) {

            putchar('[');
            for (int i = 0; i < g_prompt_len; i++) putchar('*');
            putchar('_');
            int pad = W - 6 - g_prompt_len - 1;
            for (int i = 0; i < pad && i < W; i++) putchar(' ');
            putchar(']');
        } else {
            printf("[%.*s_", W-6, g_prompt_buf);
            int pad = W - 5 - g_prompt_len;
            for (int i = 0; i < pad && i < W; i++) putchar(' ');
            putchar(']');
        }
        pads(3, footer_row, "[Enter] Confirm    [Esc] Cancel", W-4);
    } else if (inj) {
        pads(3, footer_row, "[Q] Cancel injection", W-4);
    } else if (fetching) {
        pads(3, footer_row, "[Q] Cancel update", W-4);
    } else if (perms) {
#ifdef __linux__
        if (g_mode == MODE_EHCI_SETUP) {
            pads(3, footer_row, "Applying EHCI patch…", W-4);
        } else
#endif
#if defined(__linux__) || defined(__FreeBSD__)
        {
            char permsmsg[64];
            snprintf(permsmsg, sizeof(permsmsg), "Installing %s rule…", perms_mechanism_name());
            pads(3, footer_row, permsmsg, W-4);
        }
#elif defined(_WIN32)
        pads(3, footer_row, "Installing driver…", W-4);
#else
        pads(3, footer_row, "Installing rule…", W-4);
#endif
    } else {
        char hints[224];
        snprintf(hints, sizeof(hints),
                 "[Enter]Inject [1-9]Select [C]ustom [P]ath [O]Sources [U]pdate "
                 "[A]uto [+]Fav [S]ettings");
        bool highlight = false;
#if defined(__linux__) || defined(__FreeBSD__) || defined(_WIN32)
        if (!g_udev_installed) {
            size_t l = strlen(hints);
            snprintf(hints + l, sizeof(hints) - l, " [X]Setup %s", perms_mechanism_name());
            highlight = true;
        }
#endif
#ifdef __linux__
        if (g_ehci_detected && !g_ehci_patched) {
            size_t l = strlen(hints);
            snprintf(hints + l, sizeof(hints) - l, " [E]HCI fix");
            highlight = true;
        }
#endif
        {
            size_t l = strlen(hints);
            snprintf(hints + l, sizeof(hints) - l, " [?]About [Q]uit");
        }
        SETCOLOR(highlight ? FG_BR_YELLOW : FG_BR_BLACK, BG_BLACK);
        pads(3, footer_row, hints, W-4);
    }

    SETCOLOR(FG_BR_WHITE, BG_BLACK);
    fflush(stdout);
}

static void draw_settings(void)
{
    int W = g_tui_w, H = g_tui_h;

    int fav_rows = g_settings.num_favorites > 0 ? g_settings.num_favorites : 1;
    int bw = W * 3 / 4; if (bw > 74) bw = 74; if (bw < 44) bw = 44;
    int bh = 9 + fav_rows;
    if (bh > H - 4) bh = H - 4;
    int x1 = (W - bw) / 2, y1 = (H - bh) / 2;
    int x2 = x1 + bw, y2 = y1 + bh;

    SETCOLOR(FG_BR_WHITE, BG_BLACK);

    for (int y = y1; y <= y2; y++) pads(x1, y, "", bw+1);

    draw_box(x1, y1, x2, y2);
    puts_at(x1+2, y1, " Settings ");

    int row = y1 + 1;

    MOVETO(x1+2, row);
    SETCOLOR(FG_BR_WHITE, BG_BLACK);
    printf("Auto-inject:     ");
    if (g_settings.auto_inject) { SETCOLOR(FG_BR_GREEN,  BG_BLACK); fputs("[ON ]", stdout); }
    else                        { SETCOLOR(FG_BR_BLACK, BG_BLACK); fputs("[OFF]", stdout); }
    SETCOLOR(FG_BR_WHITE, BG_BLACK);
    fputs("  (A)", stdout);
    row++;

    MOVETO(x1+2, row);
    SETCOLOR(FG_BR_WHITE, BG_BLACK);
    printf("Launch on boot:  ");
    if (g_settings.launch_on_boot) { SETCOLOR(FG_BR_GREEN,  BG_BLACK); fputs("[ON ]", stdout); }
    else                           { SETCOLOR(FG_BR_BLACK, BG_BLACK); fputs("[OFF]", stdout); }
    SETCOLOR(FG_BR_WHITE, BG_BLACK);
    fputs("  (B)", stdout);
    row++;

    SETCOLOR(FG_BR_BLACK, BG_BLACK);
    puts_at(x1+2, row, "Runs `omnircm-cli --daemon` at login (auto-inject only, no window).");
    SETCOLOR(FG_BR_WHITE, BG_BLACK);
    row++;

    draw_hline(row, x1+1, x2-1); row++;

    SETCOLOR(FG_BR_BLACK, BG_BLACK);
    puts_at(x1+2, row, "Favorites:"); row++;
    if (g_settings.num_favorites == 0) {
        puts_at(x1+4, row, "(none, use [+] on main screen to add)");
        row++;
    }
    for (int i = 0; i < g_settings.num_favorites && row < y2-1; i++, row++) {
        bool hi = (g_settings_cursor == i);
        MOVETO(x1+2, row);
        if (hi) { SETCOLOR(FG_BR_WHITE, BG_BLACK); BOLD_ON(); }
        else     SETCOLOR(FG_BR_BLACK, BG_BLACK);
        printf("[%d] %-16s  %.*s",
               i+1, g_settings.favorites[i].name,
               bw - 26, g_settings.favorites[i].path);
        BOLD_OFF(); SETCOLOR(FG_BR_WHITE, BG_BLACK);
        if (hi) { MOVETO(x2-7, row); SETCOLOR(FG_RED, BG_BLACK); fputs("[D]del", stdout); }
        SETCOLOR(FG_BR_WHITE, BG_BLACK);
    }

    draw_hline(y2-1, x1+1, x2-1);
    SETCOLOR(FG_BR_BLACK, BG_BLACK);
    puts_at(x1+2, y2-1+1 < y2 ? y2-1 : y2,
            "[↑↓]Navigate [D]elete fav [A]uto [B]oot [Esc/S]Close");
    SETCOLOR(FG_BR_WHITE, BG_BLACK);
    fflush(stdout);
}

static void draw_sources(void)
{
    int W = g_tui_w, H = g_tui_h;

    int src_rows = g_settings.num_sources > 0 ? g_settings.num_sources : 1;
    int bw = W * 3 / 4; if (bw > 74) bw = 74; if (bw < 44) bw = 44;
    int bh = 5 + src_rows;
    if (bh > H - 4) bh = H - 4;
    int x1 = (W - bw) / 2, y1 = (H - bh) / 2;
    int x2 = x1 + bw, y2 = y1 + bh;

    SETCOLOR(FG_BR_WHITE, BG_BLACK);
    for (int y = y1; y <= y2; y++) pads(x1, y, "", bw+1);

    draw_box(x1, y1, x2, y2);
    puts_at(x1+2, y1, " Payload sources ");

    int row = y1 + 1;
    SETCOLOR(FG_BR_BLACK, BG_BLACK);
    puts_at(x1+2, row, "Fetch a payload from any GitHub repo's latest release.");
    SETCOLOR(FG_BR_WHITE, BG_BLACK);
    row++;

    draw_hline(row, x1+1, x2-1); row++;

    if (g_settings.num_sources == 0) {
        SETCOLOR(FG_BR_BLACK, BG_BLACK);
        puts_at(x1+2, row, "(none yet, press N to add one)");
        SETCOLOR(FG_BR_WHITE, BG_BLACK);
        row++;
    }
    for (int i = 0; i < g_settings.num_sources && row < y2-1; i++, row++) {
        bool hi = (g_sources_cursor == i);
        MOVETO(x1+2, row);
        if (hi) { SETCOLOR(FG_BR_WHITE, BG_BLACK); BOLD_ON(); }
        else     SETCOLOR(FG_BR_BLACK, BG_BLACK);
        printf("%-16.16s  %.*s", g_settings.sources[i].name,
               bw - 26, g_settings.sources[i].repo);
        BOLD_OFF(); SETCOLOR(FG_BR_WHITE, BG_BLACK);
        if (hi) { MOVETO(x2-7, row); SETCOLOR(FG_RED, BG_BLACK); fputs("[D]del", stdout); }
        SETCOLOR(FG_BR_WHITE, BG_BLACK);
    }

    draw_hline(y2-1, x1+1, x2-1);
    SETCOLOR(FG_BR_BLACK, BG_BLACK);
    puts_at(x1+2, y2-1+1 < y2 ? y2-1 : y2,
            "[N]ew  [↑↓]Navigate  [D]elete  [Esc/O]Close");
    SETCOLOR(FG_BR_WHITE, BG_BLACK);
    fflush(stdout);
}

static void draw_about(void)
{
    int W = g_tui_w, H = g_tui_h;

    int bw = W * 3 / 4; if (bw > 62) bw = 62; if (bw < 44) bw = 44;
    int bh = 19;
    if (bh > H - 4) bh = H - 4;
    int x1 = (W - bw) / 2, y1 = (H - bh) / 2;
    int x2 = x1 + bw, y2 = y1 + bh;

    SETCOLOR(FG_BR_WHITE, BG_BLACK);
    for (int y = y1; y <= y2; y++) pads(x1, y, "", bw+1);
    draw_box(x1, y1, x2, y2);

    int row = y1 + 1;
    BOLD_ON();
    { char t[32]; snprintf(t, sizeof(t), "%s", OMNIRCM_CLI_NAME); puts_at(x1 + (bw-(int)strlen(t))/2, row, t); }
    BOLD_OFF(); row++;

    SETCOLOR(FG_BR_GREEN, BG_BLACK);
    { char t[16]; snprintf(t, sizeof(t), "v%s", OMNIRCM_CLI_VER_STR);
      puts_at(x1 + (bw-(int)strlen(t))/2, row, t); }
    SETCOLOR(FG_BR_BLACK, BG_BLACK); row++;
    { const char *t = "Terminal Tegra X1 RCM payload injector";
      puts_at(x1 + (bw-(int)strlen(t))/2, row, t); } row++;
    SETCOLOR(FG_BR_WHITE, BG_BLACK);
    row++;

    draw_hline(row, x1+1, x2-1); row++;
    SETCOLOR(FG_BR_BLACK, BG_BLACK); puts_at(x1+2, row, "Based on"); SETCOLOR(FG_BR_WHITE, BG_BLACK); row++;
    puts_at(x1+3, row, "OmniRCM (desktop) by DefenderOfHyrule"); row++;
    puts_at(x1+3, row, "TegraRcmSmash by rajkosto"); row++;
    puts_at(x1+3, row, "JTegraNX by dylwedma11748"); row++;
    puts_at(x1+3, row, "CrystalRCM by prayerie"); row++;

    draw_hline(row, x1+1, x2-1); row++;
    SETCOLOR(FG_BR_BLACK, BG_BLACK); puts_at(x1+2, row, "Built with"); SETCOLOR(FG_BR_WHITE, BG_BLACK); row++;
#ifdef _WIN32
    puts_at(x1+3, row, "C99  ·  libusb-1.0  ·  Win32 Console API"); row++;
#else
    puts_at(x1+3, row, "C99  ·  libusb-1.0  ·  POSIX termios"); row++;
#endif

    draw_hline(row, x1+1, x2-1); row++;
    if (g_update_available) {
        SETCOLOR(FG_BR_BLUE, BG_BLACK);
        char t[64]; snprintf(t, sizeof(t), "Update available: v%s", g_update_version);
        puts_at(x1+2, row, t);
        SETCOLOR(FG_BR_WHITE, BG_BLACK);
    } else if (g_settings.update_repo[0]) {
        SETCOLOR(FG_BR_BLACK, BG_BLACK);
        puts_at(x1+2, row, "Update checks: up to date");
        SETCOLOR(FG_BR_WHITE, BG_BLACK);
    } else {
        SETCOLOR(FG_BR_BLACK, BG_BLACK);
        puts_at(x1+2, row, "Update checks: not configured (see README)");
        SETCOLOR(FG_BR_WHITE, BG_BLACK);
    }
    row++;

    draw_hline(y2-1, x1+1, x2-1);
    SETCOLOR(FG_BR_BLACK, BG_BLACK);
    puts_at(x1+2, y2-1, "[Esc/?] Close");
    SETCOLOR(FG_BR_WHITE, BG_BLACK);
    fflush(stdout);
}

static void redraw(void)
{
    pthread_mutex_lock(&g_lock);
    if (g_too_small) {
        printf("\x1b[1;1HTerminal too small (need %dx%d)", MIN_WIDTH, MIN_HEIGHT);
        fflush(stdout);
        g_need_redraw = false;
        pthread_mutex_unlock(&g_lock);
        return;
    }
    draw_main();
    if (g_mode == MODE_SETTINGS)
        draw_settings();
    else if (g_mode == MODE_SOURCES)
        draw_sources();
    else if (g_mode == MODE_ABOUT)
        draw_about();
    g_need_redraw = false;
    pthread_mutex_unlock(&g_lock);
}

static void *inject_thread(void *arg)
{
    (void)arg;
    char path[PATH_BUF_LEN];
    pthread_mutex_lock(&g_lock);
    snprintf(path, sizeof(path), "%s", selected_path());
    pthread_mutex_unlock(&g_lock);

    rcm_injection_result_t res = rcm_inject(path, tui_log_cb, NULL, &g_cancel_flag);

    pthread_mutex_lock(&g_lock);
    g_result    = res;
    g_has_result = true;
    if (res.device_id[0])
        snprintf(g_device_id, sizeof(g_device_id), "%s", res.device_id);
#ifdef __linux__
    if (res.controller_is_ehci)
        g_ehci_detected = true;
#endif
    g_mode      = MODE_NORMAL;
    g_need_redraw = true;
    pthread_mutex_unlock(&g_lock);
    return NULL;
}

static void *fetch_thread(void *arg)
{
    (void)arg;
    payload_mgr_fetch_all(tui_log_cb, NULL, &g_fetch_cancel);
    pthread_mutex_lock(&g_lock);
    g_mode = MODE_NORMAL;
    g_need_redraw = true;
    pthread_mutex_unlock(&g_lock);
    return NULL;
}

static int read_key(void)
{
    int c = term_io_read_byte();
    if (c < 0) return -1;
    if (c == 0x1b) {
        if (term_io_key_ready(40)) {
            int c2 = term_io_read_byte();
            if (c2 == '[') {
                if (term_io_key_ready(40)) {
                    int c3 = term_io_read_byte();
                    switch (c3) {
                    case 'A': return 0x100;
                    case 'B': return 0x101;
                    case 'C': return 0x102;
                    case 'D': return 0x103;
                    }
                }
                return -1;
            }
        }
        return 0x1b;
    }
    return c;
}

static void start_inject(void)
{
    if (!can_inject()) return;
    g_mode = MODE_INJECT;
    g_has_result = false;
    g_log_count = 0;
    g_cancel_flag = 0;
    g_need_redraw = true;
    pthread_t t;
    pthread_create(&t, NULL, inject_thread, NULL);
    pthread_detach(t);
}

static void start_source_wizard(void)
{
    memset(&g_src_draft, 0, sizeof(g_src_draft));
    g_mode = MODE_PROMPT_SRC_NAME;
    g_prompt_mask = false;
    g_prompt_buf[0] = '\0'; g_prompt_len = 0;
    snprintf(g_prompt_label, sizeof(g_prompt_label), "Source name (e.g. my-payload):");
    g_need_redraw = true;
}

static void handle_key(int k)
{
    pthread_mutex_lock(&g_lock);

    if (g_mode == MODE_PROMPT_PATH || g_mode == MODE_PROMPT_FAV_NAME ||
        g_mode == MODE_UDEV_PASSWORD || g_mode == MODE_EHCI_PASSWORD ||
        g_mode == MODE_PROMPT_SRC_NAME ||
        g_mode == MODE_PROMPT_SRC_REPO || g_mode == MODE_PROMPT_SRC_ASSET ||
        g_mode == MODE_PROMPT_SRC_ZIPPAT) {
        if (k == '\r' || k == '\n') {
            if (g_mode == MODE_PROMPT_PATH) {
                snprintf(g_custom_path, sizeof(g_custom_path), "%s", g_prompt_buf);
                g_sel = sel_custom();
                save_selection();
                g_mode = MODE_NORMAL;
            } else if (g_mode == MODE_PROMPT_FAV_NAME) {
                settings_add_favorite(&g_settings, g_prompt_buf, g_custom_path);
                settings_save(&g_settings);
                g_sel = sel_fav_base() + g_settings.num_favorites - 1;
                g_mode = MODE_NORMAL;
            } else if (g_mode == MODE_PROMPT_SRC_NAME) {
                if (g_prompt_len == 0) { pthread_mutex_unlock(&g_lock); return; }
                snprintf(g_src_draft.name, sizeof(g_src_draft.name), "%s", g_prompt_buf);
                g_prompt_buf[0] = '\0'; g_prompt_len = 0;
                snprintf(g_prompt_label, sizeof(g_prompt_label), "GitHub repo (owner/repo):");
                g_mode = MODE_PROMPT_SRC_REPO;
            } else if (g_mode == MODE_PROMPT_SRC_REPO) {
                if (g_prompt_len == 0) { pthread_mutex_unlock(&g_lock); return; }
                snprintf(g_src_draft.repo, sizeof(g_src_draft.repo), "%s", g_prompt_buf);
                g_prompt_buf[0] = '\0'; g_prompt_len = 0;
                snprintf(g_prompt_label, sizeof(g_prompt_label),
                         "Release asset filename (e.g. hekate_ctcaer_*.zip):");
                g_mode = MODE_PROMPT_SRC_ASSET;
            } else if (g_mode == MODE_PROMPT_SRC_ASSET) {
                if (g_prompt_len == 0) { pthread_mutex_unlock(&g_lock); return; }
                snprintf(g_src_draft.asset_match, sizeof(g_src_draft.asset_match), "%s", g_prompt_buf);
                g_prompt_buf[0] = '\0'; g_prompt_len = 0;
                snprintf(g_prompt_label, sizeof(g_prompt_label),
                         "Zip inner file, e.g. *.bin (blank = asset isn't a zip):");
                g_mode = MODE_PROMPT_SRC_ZIPPAT;
            } else if (g_mode == MODE_PROMPT_SRC_ZIPPAT) {
                if (g_prompt_len > 0) {
                    g_src_draft.is_zip = true;
                    snprintf(g_src_draft.zip_inner_pattern, sizeof(g_src_draft.zip_inner_pattern),
                             "%s", g_prompt_buf);
                } else {
                    g_src_draft.is_zip = false;
                    g_src_draft.zip_inner_pattern[0] = '\0';
                }
                if (settings_add_source(&g_settings, &g_src_draft)) {
                    settings_save(&g_settings);
                    payload_mgr_set_sources(g_settings.sources, g_settings.num_sources);
                    char msg[96];
                    snprintf(msg, sizeof(msg), "Added payload source \"%s\". Press U to fetch it.",
                             g_src_draft.name);
                    log_append(msg);
                } else {
                    char msg[96];
                    snprintf(msg, sizeof(msg),
                             "[ERROR] A payload source named \"%s\" already exists.", g_src_draft.name);
                    log_append(msg);
                }
                g_prompt_buf[0] = '\0'; g_prompt_len = 0;
                g_mode = MODE_SOURCES;
            } else {
#if defined(__linux__) || defined(__FreeBSD__)
                bool was_ehci = (g_mode == MODE_EHCI_PASSWORD);
                char pw_copy[256];
                strncpy(pw_copy, g_prompt_buf, sizeof(pw_copy) - 1);
                pw_copy[sizeof(pw_copy) - 1] = '\0';
                memset(g_prompt_buf, 0, sizeof(g_prompt_buf));
                g_prompt_len = 0;
#ifdef __linux__
                if (was_ehci) {
                    g_mode = MODE_EHCI_SETUP;
                    g_need_redraw = true;
                    pthread_mutex_unlock(&g_lock);
                    start_ehci_setup(pw_copy);
                    memset(pw_copy, 0, sizeof(pw_copy));
                    return;
                }
#else
                (void)was_ehci;
#endif
                g_mode = MODE_PERMS_SETUP;
                g_need_redraw = true;
                pthread_mutex_unlock(&g_lock);
                start_udev_setup(pw_copy);
                memset(pw_copy, 0, sizeof(pw_copy));
                return;
#else
                g_mode = MODE_NORMAL;
#endif
            }
            g_need_redraw = true;
        } else if (k == 0x1b) {
            memset(g_prompt_buf, 0, sizeof(g_prompt_buf));
            g_prompt_len = 0;
            bool was_src_wizard = (g_mode == MODE_PROMPT_SRC_NAME || g_mode == MODE_PROMPT_SRC_REPO ||
                                   g_mode == MODE_PROMPT_SRC_ASSET || g_mode == MODE_PROMPT_SRC_ZIPPAT);
            g_mode = was_src_wizard ? MODE_SOURCES : MODE_NORMAL;
            g_need_redraw = true;
        } else if (k == 0x7f || k == 0x08) {
            if (g_prompt_len > 0) { g_prompt_buf[--g_prompt_len] = '\0'; g_need_redraw = true; }
        } else if (k >= 0x20 && k < 0x7f && g_prompt_len < (int)sizeof(g_prompt_buf)-1) {
            g_prompt_buf[g_prompt_len++] = (char)k;
            g_prompt_buf[g_prompt_len] = '\0';
            g_need_redraw = true;
        }
        pthread_mutex_unlock(&g_lock);
        return;
    }

    if (g_mode == MODE_SETTINGS) {
        if (k == 'a' || k == 'A') {
            g_settings.auto_inject = !g_settings.auto_inject;
            settings_save(&g_settings);
            g_need_redraw = true;
        } else if (k == 'b' || k == 'B') {
            bool want = !g_settings.launch_on_boot;
            char err[160] = { 0 };
            if (autostart_set(want, err, sizeof(err))) {
                g_settings.launch_on_boot = want;
                settings_save(&g_settings);
                log_append(want ? "✓ Launch on boot enabled."
                                : "Launch on boot disabled.");
            } else {
                log_append(err[0] ? err : "[ERROR] Could not update launch-on-boot setting.");
            }
            g_need_redraw = true;
        } else if (k == 0x100) {
            if (g_settings_cursor > 0) { g_settings_cursor--; g_need_redraw = true; }
        } else if (k == 0x101) {
            if (g_settings_cursor < g_settings.num_favorites - 1)
                { g_settings_cursor++; g_need_redraw = true; }
        } else if ((k == 'd' || k == 'D') && g_settings.num_favorites > 0) {
            settings_remove_favorite(&g_settings, g_settings_cursor);
            settings_save(&g_settings);
            if (g_settings_cursor >= g_settings.num_favorites && g_settings_cursor > 0)
                g_settings_cursor--;

            if (g_sel >= sel_fav_base()) {
                int fi = g_sel - sel_fav_base();
                if (fi >= g_settings.num_favorites) g_sel = 0;
            }
            g_need_redraw = true;
        } else if (k == 's' || k == 'S' || k == 0x1b) {
            g_mode = MODE_NORMAL; g_need_redraw = true;
        }
        pthread_mutex_unlock(&g_lock);
        return;
    }

    if (g_mode == MODE_SOURCES) {
        if (k == 'n' || k == 'N') {
            start_source_wizard();
        } else if (k == 0x100) {
            if (g_sources_cursor > 0) { g_sources_cursor--; g_need_redraw = true; }
        } else if (k == 0x101) {
            if (g_sources_cursor < g_settings.num_sources - 1)
                { g_sources_cursor++; g_need_redraw = true; }
        } else if ((k == 'd' || k == 'D') && g_settings.num_sources > 0) {
            settings_remove_source(&g_settings, g_sources_cursor);
            settings_save(&g_settings);
            payload_mgr_set_sources(g_settings.sources, g_settings.num_sources);
            if (g_sources_cursor >= g_settings.num_sources && g_sources_cursor > 0)
                g_sources_cursor--;
            if (g_sel >= payload_mgr_count()) g_sel = 0;
            g_need_redraw = true;
        } else if (k == 'o' || k == 'O' || k == 0x1b) {
            g_mode = MODE_NORMAL; g_need_redraw = true;
        }
        pthread_mutex_unlock(&g_lock);
        return;
    }

    if (g_mode == MODE_ABOUT) {
        if (k == '?' || k == 0x1b) { g_mode = MODE_NORMAL; g_need_redraw = true; }
        pthread_mutex_unlock(&g_lock);
        return;
    }

    if (g_mode == MODE_INJECT) {
        if (k == 'q' || k == 'Q' || k == 0x1b) g_cancel_flag = 1;
        pthread_mutex_unlock(&g_lock);
        return;
    }

    if (g_mode == MODE_PERMS_SETUP || g_mode == MODE_EHCI_SETUP) {
        pthread_mutex_unlock(&g_lock);
        return;
    }

    if (g_mode == MODE_FETCH) {
        if (k == 'q' || k == 'Q' || k == 0x1b) g_fetch_cancel = 1;
        pthread_mutex_unlock(&g_lock);
        return;
    }

    if (k == 'q' || k == 'Q') {
        g_should_quit = true;
    } else if (k >= '1' && k <= '9' && (k - '1') < payload_mgr_count()) {

        int idx = k - '1';
        g_sel = idx; save_selection(); g_need_redraw = true;
    } else if (k == 'c' || k == 'C') {

        g_sel = sel_custom(); save_selection(); g_need_redraw = true;
    } else if (k == 'p' || k == 'P') {

        g_mode = MODE_PROMPT_PATH;
        g_prompt_mask = false;
        snprintf(g_prompt_buf, sizeof(g_prompt_buf), "%s", g_custom_path);
        g_prompt_len = (int)strlen(g_prompt_buf);
        snprintf(g_prompt_label, sizeof(g_prompt_label), "Enter path to .bin payload:");
        g_need_redraw = true;
    } else if (k == '+' || k == 'v' || k == 'V') {

        if (g_custom_path[0] && file_exists(g_custom_path)) {
            g_mode = MODE_PROMPT_FAV_NAME;
            g_prompt_mask = false;
            g_prompt_buf[0] = '\0'; g_prompt_len = 0;
            snprintf(g_prompt_label, sizeof(g_prompt_label),
                     "Name for favorite (%.30s):", g_custom_path);
            g_need_redraw = true;
        }
    } else if (k == 'u' || k == 'U') {

        g_mode = MODE_FETCH;
        g_log_count = 0;
        g_fetch_cancel = 0;
        g_need_redraw = true;
        pthread_t t; pthread_create(&t, NULL, fetch_thread, NULL); pthread_detach(t);
    } else if (k == 'a' || k == 'A') {
        g_settings.auto_inject = !g_settings.auto_inject;
        settings_save(&g_settings); g_need_redraw = true;
    } else if (k == 'o' || k == 'O') {
        g_mode = MODE_SOURCES;
        g_sources_cursor = 0; g_need_redraw = true;
    } else if (k == 's' || k == 'S') {
        g_mode = MODE_SETTINGS;
        g_settings_cursor = 0; g_need_redraw = true;
    } else if (k == '?') {
        g_mode = MODE_ABOUT; g_need_redraw = true;
    } else if (k == 'l' || k == 'L') {
        g_log_count = 0; g_need_redraw = true;
    } else if (k == 'x' || k == 'X') {
#if defined(__linux__) || defined(__FreeBSD__)
        if (!g_udev_installed) {
            char err[160];
            const char *path = perms_write_install_script(err, sizeof(err));
            if (!path) {
                log_append(err);
                g_need_redraw = true;
            } else {
                snprintf(g_perms_script_path, sizeof(g_perms_script_path), "%s", path);

                if (geteuid() == 0) {
                    g_mode = MODE_PERMS_SETUP;
                    g_need_redraw = true;
                    pthread_mutex_unlock(&g_lock);
                    start_udev_setup("");
                    return;
                }
                
                g_mode = MODE_UDEV_PASSWORD;
                g_prompt_buf[0] = '\0'; g_prompt_len = 0;
                g_prompt_mask = true;
                snprintf(g_prompt_label, sizeof(g_prompt_label),
                         perms_sudo_available()
                             ? "Sudo password to install %s rule:"
                             : "Root password (via su) to install %s rule:",
                         perms_mechanism_name());
                g_need_redraw = true;
            }
        }
#elif defined(_WIN32)

        if (!g_udev_installed) {
            g_perms_script_path[0] = '\0';
            g_mode = MODE_PERMS_SETUP;
            g_need_redraw = true;
            pthread_mutex_unlock(&g_lock);
            start_udev_setup("");
            return;
        }
#endif
    } else if (k == 'e' || k == 'E') {
#ifdef __linux__
        if (!g_ehci_detected) {
            log_append("No USB 2.0 (EHCI) controller detected on the last injection attempt.");
            g_need_redraw = true;
        } else if (g_ehci_patched) {
            log_append("EHCI limit already patched this session. Try injecting again.");
            g_need_redraw = true;
        } else if (geteuid() == 0) {
            g_mode = MODE_EHCI_SETUP;
            g_need_redraw = true;
            pthread_mutex_unlock(&g_lock);
            start_ehci_setup("");
            return;
        } else {
            g_mode = MODE_EHCI_PASSWORD;
            g_prompt_buf[0] = '\0'; g_prompt_len = 0;
            g_prompt_mask = true;
            snprintf(g_prompt_label, sizeof(g_prompt_label),
                     "Sudo password to apply the EHCI patch:");
            g_need_redraw = true;
        }
#endif
    } else if (k == '\r' || k == '\n') {
        if (can_inject()) {
            pthread_mutex_unlock(&g_lock);
            pthread_mutex_lock(&g_lock);
            start_inject();
        }
    }

    pthread_mutex_unlock(&g_lock);
}

int tui_run(const char *initial_payload_path)
{

    settings_load(&g_settings);
    payload_mgr_init();
    payload_mgr_set_sources(g_settings.sources, g_settings.num_sources);
    restore_selection();

#if defined(__linux__) || defined(__FreeBSD__)
    g_udev_installed = perms_is_installed();
    if (!g_udev_installed) {
        char msg[96];
        snprintf(msg, sizeof(msg), "%s rule not installed. "
                 "Press X to set it up (allows running without root).",
                 perms_mechanism_name());
        log_append(msg);
    }
#endif

    if (g_settings.update_repo[0]) {
        pthread_t t;
        pthread_create(&t, NULL, update_check_thread, NULL);
        pthread_detach(t);
    }

    if (initial_payload_path) {
        snprintf(g_custom_path, sizeof(g_custom_path), "%s", initial_payload_path);
        g_sel = sel_custom();
    }

    recompute_layout();
    if (g_too_small) {
        fprintf(stderr, "Terminal too small: need at least %dx%d\n",
                MIN_WIDTH, MIN_HEIGHT);
        return 1;
    }
    if (setup_terminal() != 0) {
        fprintf(stderr, "Could not set up terminal\n");
        return 1;
    }

    time_t last_poll = 0;

#ifdef _WIN32
    int last_cols = g_tui_w, last_rows = g_tui_h;
#endif

    while (!g_should_quit) {
#ifdef _WIN32
        {
            int cur_cols, cur_rows;
            term_io_get_size(&cur_cols, &cur_rows);
            if (cur_cols != last_cols || cur_rows != last_rows) {
                last_cols = cur_cols; last_rows = cur_rows;
                g_resize_pending = 1;
            }
        }
#endif
        if (g_resize_pending) {
            g_resize_pending = 0;
            pthread_mutex_lock(&g_lock);
            recompute_layout();
            g_need_redraw = true;
            pthread_mutex_unlock(&g_lock);
        }

        if (g_need_redraw) redraw();

        if (term_io_key_ready(200)) {
            int k = read_key();
            if (k >= 0) handle_key(k);
        }

        pthread_mutex_lock(&g_lock);
        bool busy = (g_mode == MODE_INJECT || g_mode == MODE_FETCH ||
                     g_mode == MODE_PERMS_SETUP || g_mode == MODE_EHCI_SETUP);
        pthread_mutex_unlock(&g_lock);
        if (busy) {
            pthread_mutex_lock(&g_lock);
            g_need_redraw = true;
            pthread_mutex_unlock(&g_lock);
        }

        time_t now = time(NULL);
        if (!busy && now != last_poll) {
            last_poll = now;
            bool present = rcm_usb_is_present() != 0;

            pthread_mutex_lock(&g_lock);
            bool became_present = (present && !g_device_present);
#ifndef __linux__
            (void)became_present;
#endif
            if (present != g_device_present) {
                g_device_present = present;
                if (!present) {
                    g_device_id[0] = '\0';
                    g_auto_fired_this_conn = false;
#ifdef __linux__
                    g_ehci_detected = false;
#endif
                }
                g_need_redraw = true;
            }
            pthread_mutex_unlock(&g_lock);

#ifdef __linux__
            if (became_present &&
                rcm_usb_probe_controller_type() == RCM_USB_CONTROLLER_EHCI_USB2) {
                pthread_mutex_lock(&g_lock);
                g_ehci_detected = true;
                log_append("Warning: this RCM device is behind a USB 2.0 (EHCI) controller.");
                log_append("  The final injection step needs a ~28KB control transfer, but");
                log_append("  Linux's EHCI driver caps those at 16KB, so it will likely");
                log_append("  fail here. Press E to apply a temporary patch, or use a USB");
                log_append("  3.0 port.");
                g_need_redraw = true;
                pthread_mutex_unlock(&g_lock);
            }
#endif

#ifdef _WIN32
            {
                static bool g_wdi_was_present = false;
                wdi_device_state_t st = wdi_install_device_state();
                bool wdi_present = (st != WDI_DEVICE_ABSENT);
                if (wdi_present != g_wdi_was_present) {
                    g_wdi_was_present = wdi_present;
                    pthread_mutex_lock(&g_lock);
                    if (!wdi_present) {
                        g_udev_installed = true;
                    } else {
                        g_udev_installed = (st != WDI_DEVICE_DRIVER_WRONG);
                        if (st == WDI_DEVICE_DRIVER_WRONG) {
                            log_append("This RCM device doesn't have the APX driver bound.");
                            log_append("  Press X to install it (UAC prompt).");
                        }
                    }
                    g_need_redraw = true;
                    pthread_mutex_unlock(&g_lock);
                }
            }
#endif


            pthread_mutex_lock(&g_lock);
            if (present && g_settings.auto_inject &&
                !g_auto_fired_this_conn && can_inject() &&
                g_mode == MODE_NORMAL) {
                g_auto_fired_this_conn = true;
                log_append("Auto-inject triggered.");
                start_inject();
            }
            pthread_mutex_unlock(&g_lock);
        }
    }

    restore_terminal();
    settings_save(&g_settings);
    return 0;
}
