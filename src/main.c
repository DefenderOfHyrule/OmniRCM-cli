#include "rcm_inject.h"
#include "rcm_usb.h"
#include "tui.h"
#include "settings.h"
#include "payload_mgr.h"
#include "ehci_patch.h"
#include "perms_install.h"
#include "autostart.h"
#include "compat_win.h"
#include "version.h"

#ifdef _WIN32
#include "wdi_install.h"
#include "tray.h"
#endif

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifndef _WIN32
#include <unistd.h>
#endif

static void print_log(const char *line, void *ctx)
{
    (void)ctx;
    printf("  %s\n", line);
}

static int run_cli(const char *payload_path)
{
    if (!rcm_usb_is_present()) {
        fprintf(stderr, "No Tegra RCM device found. Put the Switch in RCM mode first.\n");
        return 1;
    }

    printf("Device found, injecting %s...\n", payload_path);

    rcm_injection_result_t result = rcm_inject(payload_path, print_log, NULL, NULL);

    printf("%s\n", rcm_result_summary(&result));

    if (result.controller_is_ehci) {
        printf("\nThis RCM device is on a USB 2.0 (EHCI) controller, which caps control\n"
               "transfers well below what the final injection step needs. Run with\n"
               "--fix-ehci to apply a temporary kernel patch (Linux, needs root), or\n"
               "plug into a USB 3.0 port instead.\n");
    }

    return result.status == RCM_RESULT_SUCCESS ? 0 : 1;
}

static int run_fix_ehci(void)
{
    if (!ehci_patch_supported()) {
        fprintf(stderr, "The EHCI patch is only available on Linux.\n");
        return 1;
    }
    printf("Raising the EHCI control-transfer limit (temporary, resets on reboot)...\n");
    fflush(stdout);
    int rc = ehci_patch_run(NULL, print_log, NULL);
    if (rc == 0) {
        printf("Done. Try injecting again.\n");
        return 0;
    }
    fprintf(stderr, "The patch did not apply (exit code %d). See the output above for why.\n", rc);
    return 1;
}

static void print_usage(const char *argv0)
{
    fprintf(stderr, "usage: %s [payload.bin] | [--daemon] | [--install-perms] | [--fix-ehci] |\n", argv0);
    fprintf(stderr, "                    [--about] | [--help]\n");
    fprintf(stderr, "  (no arguments)   launch the interactive TUI\n");
    fprintf(stderr, "  payload.bin      inject immediately, non-interactively, then exit\n");
    fprintf(stderr, "  --daemon         headless auto-inject loop (see \"Launch on boot\" in the TUI);\n");
    fprintf(stderr, "                   on Windows it lives in the tray and can open the TUI from there\n");
    fprintf(stderr, "  --install-perms  install the udev/devd rule (Linux/FreeBSD) or the APX\n");
    fprintf(stderr, "                   driver (Windows) for this platform, non-interactively\n");
    fprintf(stderr, "  --fix-ehci       (Linux) temporarily raise the EHCI control-transfer limit,\n");
    fprintf(stderr, "                   needed if your RCM device is on a USB 2.0-only port\n");
    fprintf(stderr, "  --about,-v       print version and credits, then exit\n");
    fprintf(stderr, "  --help,-h        show this message\n");
}

static int run_install_perms(void)
{
    printf("Device-access mechanism for this platform: %s\n", perms_mechanism_name());
    if (perms_mechanism() == PERMS_MECHANISM_NONE) {
        printf("Nothing to install here. libusb works without extra setup.\n");
        return 0;
    }
    if (perms_is_installed()) {
        printf("Looks already installed (a matching rule was found).\n");
        return 0;
    }

    char err[160];
    const char *path = perms_write_install_script(err, sizeof(err));
    if (!path) {
        fprintf(stderr, "Could not write the install script: %s\n", err);
        return 1;
    }

#ifdef _WIN32
    printf("Requesting elevation to install the APX driver (a UAC prompt may appear)...\n");
    fflush(stdout);
    int rc = perms_run_elevated_script(path, NULL);
    if (rc == PERMS_ELEVATE_SUCCESS) {
        printf("Driver installed. Unplug and replug the Switch (in RCM).\n");
        return 0;
    }
    fprintf(stderr, "Driver install did not complete: %s\n",
            wdi_install_error_string(wdi_install_last_code()));
    fprintf(stderr, "You can also right-click omnircm-cli.exe and choose\n"
                     "\"Run as administrator\", then run --install-perms again.\n");
    return 1;
#else
    if (perms_supports_piped_elevation() && perms_sudo_available()) {
        printf("Wrote %s\nRun it as root, e.g.:\n  sudo sh '%s'\n", path, path);
    } else {
        char hint[512];
        perms_manual_run_hint(path, hint, sizeof(hint));
        printf("Wrote %s\nRun it as root, e.g.:\n  %s\n", path, hint);
        if (!perms_sudo_available())
            printf("(sudo was not found; plain su, not su -, keeps your login identifiable)\n");
    }
    return 0;
#endif
}

static void print_about(void)
{
    printf("%s v%s\n", OMNIRCM_CLI_NAME, OMNIRCM_CLI_VER_STR);
    printf("Terminal Tegra X1 RCM payload injector for Linux, macOS, FreeBSD & Windows\n\n");
    printf("A companion CLI for the OmniRCM desktop app, kept at feature and\n");
    printf("visual parity with it wherever a terminal allows.\n\n");
    printf("Based on\n");
    printf("  OmniRCM (desktop) by DefenderOfHyrule\n");
    printf("  TegraRcmSmash by rajkosto\n");
    printf("  JTegraNX by dylwedma11748\n");
    printf("  CrystalRCM by prayerie\n");
    printf("  Quark.NET by DefenderOfHyrule\n\n");
    printf("Built with\n");
#ifdef _WIN32
    printf("  C99  ·  libusb-1.0  ·  Win32 Console API\n");
#else
    printf("  C99  ·  libusb-1.0  ·  POSIX termios\n");
#endif
}

static const char *resolve_selected_payload(const settings_t *s, char *buf, size_t bufsz)
{
    const char *key = s->last_payload_key;

    payload_entry_t *all = payload_mgr_all();
    for (int i = 0; i < payload_mgr_count(); i++) {
        if (strcmp(key, all[i].cache_key) == 0) {
            snprintf(buf, bufsz, "%s", all[i].local_path);
            return buf;
        }
    }
    if (strcmp(key, "custom") == 0) {
        snprintf(buf, bufsz, "%s", s->last_custom_path);
        return buf;
    }
    if (strncmp(key, "fav:", 4) == 0) {
        int fidx = atoi(key + 4);
        if (fidx >= 0 && fidx < s->num_favorites) {
            snprintf(buf, bufsz, "%s", s->favorites[fidx].path);
            return buf;
        }
    }
    buf[0] = '\0';
    return buf;
}

static volatile sig_atomic_t g_daemon_stop   = 0;
static volatile sig_atomic_t g_daemon_paused = 0;
static volatile sig_atomic_t g_daemon_reload = 0;
static volatile sig_atomic_t g_daemon_busy   = 0;
static void daemon_signal(int sig) { (void)sig; g_daemon_stop = 1; }

static void daemon_timestamp(char *buf, size_t bufsz)
{
    time_t now = time(NULL);
    struct tm tmv;
    localtime_r(&now, &tmv);
    strftime(buf, bufsz, "%H:%M:%S", &tmv);
}

static void daemon_log(const char *line, void *ctx)
{
    (void)ctx;
    char ts[16];
    daemon_timestamp(ts, sizeof(ts));
    printf("[%s]   %s\n", ts, line);
    fflush(stdout);
}

static void daemon_say(const char *msg)
{
    char ts[16];
    daemon_timestamp(ts, sizeof(ts));
    printf("[%s] %s\n", ts, msg);
    fflush(stdout);
}

#ifdef _WIN32

static void tray_tui_start(void)
{
    g_daemon_paused = 1;

    for (int i = 0; g_daemon_busy && i < 400; i++)
        Sleep(50);
}
static void tray_tui_exit(void) { g_daemon_reload = 1; }
static void tray_quit(void)     { g_daemon_stop = 1; }

static bool daemon_tray_start(void)
{
    tray_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.app_name     = OMNIRCM_CLI_NAME;
    cfg.icon_rgb     = 0xE4002B;
    cfg.on_tui_start = tray_tui_start;
    cfg.on_tui_exit  = tray_tui_exit;
    cfg.on_quit      = tray_quit;
    if (!tray_start(&cfg)) return false;

    tray_detach_console_if_owned();
    return true;
}
#endif

static int run_daemon(void)
{

    setvbuf(stdout, NULL, _IONBF, 0);

    bool tray_on = false;
#ifdef _WIN32
    if (!tray_single_instance("OmniRCM-cli-daemon")) {
        fprintf(stderr, "%s is already running in the background (look for its tray icon).\n",
                OMNIRCM_CLI_NAME);
        return 0;
    }
    tray_on = daemon_tray_start();
#endif

    settings_t settings;
    settings_load(&settings);
    payload_mgr_init();
    payload_mgr_set_sources(settings.sources, settings.num_sources);

    char ts[16];
    daemon_timestamp(ts, sizeof(ts));
    printf("[%s] %s v%s daemon starting.\n", ts, OMNIRCM_CLI_NAME, OMNIRCM_CLI_VER_STR);

    char path_buf[PAYLOAD_PATH_LEN2];
    const char *payload_path = resolve_selected_payload(&settings, path_buf, sizeof(path_buf));

    if (!settings.auto_inject) {
        fprintf(stderr, "auto_inject is OFF in settings.json, nothing for the daemon to do.\n");
        fprintf(stderr, "Enable it from the TUI (press A), or set \"auto_inject\": true, then restart.\n");
        if (!tray_on) return 1;
    } else if (!payload_path[0]) {
        fprintf(stderr, "No payload selected in settings.json, nothing for the daemon to inject.\n");
        if (!tray_on) return 1;
    } else {
        printf("[%s] Selected payload: %s\n", ts, payload_path);
    }

    signal(SIGINT,  daemon_signal);
    signal(SIGTERM, daemon_signal);

    bool was_present = false;
    while (!g_daemon_stop) {
        if (g_daemon_paused) {
            if (!g_daemon_reload) {
                usleep(100000);
                continue;
            }
            g_daemon_reload = 0;
            settings_load(&settings);
            payload_mgr_set_sources(settings.sources, settings.num_sources);
            payload_path = resolve_selected_payload(&settings, path_buf, sizeof(path_buf));

            was_present = rcm_usb_is_present() != 0;
            g_daemon_paused = 0;
            daemon_say("TUI closed, settings reloaded.");
        }

        bool active  = settings.auto_inject && payload_path[0];
        bool present = active && rcm_usb_is_present() != 0;

        if (present && !was_present) {
            daemon_timestamp(ts, sizeof(ts));
            printf("[%s] RCM device connected, injecting %s...\n", ts, payload_path);
            fflush(stdout);

            g_daemon_busy = 1;
            rcm_injection_result_t result = rcm_inject(payload_path, daemon_log, NULL, NULL);
            g_daemon_busy = 0;

            daemon_timestamp(ts, sizeof(ts));
            printf("[%s] %s\n", ts, rcm_result_summary(&result));
            fflush(stdout);
        }
        was_present = present;

        for (int i = 0; i < 5 && !g_daemon_stop; i++)
            usleep(100000);
    }

#ifdef _WIN32
    tray_stop();
#endif
    daemon_say("Shutting down.");
    return 0;
}

int main(int argc, char **argv)
{
    setvbuf(stdout, NULL, _IOFBF, 32768);

#ifdef _WIN32
    if (argc == 2 && strcmp(argv[1], "--install-driver-elevated") == 0) {
        return wdi_install_run();
    }
    if (argc == 2 && strcmp(argv[1], "--create-autostart-task") == 0) {
        return autostart_create_task_elevated();
    }
    if (argc == 2 && strcmp(argv[1], "--remove-autostart-task") == 0) {
        return autostart_remove_task_elevated();
    }
#endif
    if (argc == 2 && (strcmp(argv[1], "--daemon") == 0)) {
        return run_daemon();
    }
    if (argc == 2 && (strcmp(argv[1], "--install-perms") == 0)) {
        return run_install_perms();
    }
    if (argc == 2 && (strcmp(argv[1], "--fix-ehci") == 0)) {
        return run_fix_ehci();
    }
    if (argc == 2 && (strcmp(argv[1], "--about") == 0 || strcmp(argv[1], "-v") == 0 ||
                      strcmp(argv[1], "--version") == 0)) {
        print_about();
        return 0;
    }
    if (argc == 2 && (strcmp(argv[1], "--help") == 0 || strcmp(argv[1], "-h") == 0)) {
        print_usage(argv[0]);
        return 0;
    }

    if (argc > 2) {
        print_usage(argv[0]);
        return 1;
    }

    if (argc == 2)
        return run_cli(argv[1]);

    return tui_run(NULL);
}
