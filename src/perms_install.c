#ifdef __linux__
#  define _XOPEN_SOURCE 700
#endif

#include "perms_install.h"
#include "settings.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#include "wdi_install.h"
#include <windows.h>
#else
#include <fcntl.h>
#include <sys/ioctl.h>
#include <sys/select.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>
#endif

#define PERMS_GROUP "nintendo_switch"

#if defined(__linux__)
#  define RULES_FILE "/etc/udev/rules.d/99-switch.rules"
#elif defined(__FreeBSD__)
#  define RULES_FILE "/etc/devd/switch-rcm.conf"
#  define HELPER_SCRIPT "/etc/devd/rcm-chgrp.sh"
#endif

perms_mechanism_t perms_mechanism(void)
{
#if defined(__linux__)
    return PERMS_MECHANISM_UDEV;
#elif defined(__FreeBSD__)
    return PERMS_MECHANISM_DEVD;
#elif defined(_WIN32)
    return PERMS_MECHANISM_WDI;
#else
    return PERMS_MECHANISM_NONE;
#endif
}

const char *perms_mechanism_name(void)
{
    switch (perms_mechanism()) {
        case PERMS_MECHANISM_UDEV: return "udev";
        case PERMS_MECHANISM_DEVD: return "devd";
        case PERMS_MECHANISM_WDI:  return "driver";
        default:                   return "none";
    }
}

#ifndef _WIN32

bool perms_supports_piped_elevation(void)
{
    return perms_mechanism() != PERMS_MECHANISM_NONE;
}

bool perms_sudo_available(void)
{
    static const char *candidates[] = {
        "/usr/bin/sudo", "/usr/local/bin/sudo", "/bin/sudo", "/sbin/sudo",
    };
    for (size_t i = 0; i < sizeof(candidates) / sizeof(candidates[0]); i++) {
        if (access(candidates[i], X_OK) == 0) return true;
    }
    return false;
}

void perms_manual_run_hint(const char *script_path, char *buf, size_t bufsz)
{
    if (access("/usr/bin/doas", X_OK) == 0 || access("/usr/local/bin/doas", X_OK) == 0) {
        snprintf(buf, bufsz, "doas sh '%s'", script_path);
    } else {
        snprintf(buf, bufsz, "su root -c \"sh '%s'\"", script_path);
    }
}

bool perms_is_installed(void)
{
#if defined(__linux__) || defined(__FreeBSD__)
    FILE *f = fopen(RULES_FILE, "r");
    if (!f) return false;
    char line[512];
    bool found = false;
    while (fgets(line, sizeof(line), f)) {
        if (strstr(line, PERMS_GROUP) ||
            strstr(line, "0x0955") || strstr(line, "0955")) {
            found = true;
            break;
        }
    }
    fclose(f);
    return found;
#else
    return true;
#endif
}

static const char *script_path(void)
{
    static char path[1024];
    if (!path[0])
        snprintf(path, sizeof(path), "%s/setup_perms.sh", settings_config_dir());
    return path;
}

const char *perms_write_install_script(char *err, size_t errlen)
{
    const char *path = script_path();
    FILE *f = fopen(path, "w");
    if (!f) {
        if (err) snprintf(err, errlen, "Could not write %s", path);
        return NULL;
    }

    const char *user = getenv("SUDO_USER");
    if (!user || !user[0]) user = getenv("DOAS_USER");
    if (!user || !user[0]) user = getenv("SU_FROM");
    char login_buf[256] = { 0 };
    if (!user || !user[0]) {
        char *ln = getlogin();
        if (ln && ln[0] && strcmp(ln, "root") != 0) {
            snprintf(login_buf, sizeof(login_buf), "%s", ln);
            user = login_buf;
        }
    }
    if (!user || !user[0]) user = getenv("USER");
    if (!user || !user[0]) user = getenv("LOGNAME");
    if (!user || !user[0]) user = "$(whoami)";

    fprintf(f, "#!/bin/sh\n");
    fprintf(f, "set -e\n");
    fprintf(f, "TARGET_USER=\"%s\"\n", user);
    fprintf(f, "if [ -z \"$TARGET_USER\" ] || [ \"$TARGET_USER\" = root ]; then\n");
    fprintf(f, "    echo \"ERROR: could not determine which user to grant device access to.\" >&2\n");
    fprintf(f, "    echo \"Refusing to add root to the %s group, that will not help your\" >&2\n", PERMS_GROUP);
    fprintf(f, "    echo \"normal (rootless) account. Run this via: sudo <path-to-omnircm-cli>\" >&2\n");
    fprintf(f, "    echo \"or plain su (no trailing dash), then run omnircm-cli from that shell.\" >&2\n");
    fprintf(f, "    exit 2\n");
    fprintf(f, "fi\n");

#if defined(__linux__)
    fprintf(f, "groupadd -f %s\n", PERMS_GROUP);
    fprintf(f, "usermod -a -G %s \"$TARGET_USER\"\n", PERMS_GROUP);
    fprintf(f, "mkdir -p /etc/udev/rules.d\n");
    fprintf(f, "echo 'SUBSYSTEMS==\"usb\", ATTRS{manufacturer}==\"NVIDIA Corp.\","
               " ATTRS{product}==\"APX\", GROUP=\"%s\"'"
               " | tee %s\n", PERMS_GROUP, RULES_FILE);
    fprintf(f, "chmod 644 %s\n", RULES_FILE);
    fprintf(f, "udevadm control --reload-rules\n");
    fprintf(f, "udevadm trigger\n");

#elif defined(__FreeBSD__)
    fprintf(f, "pw groupshow %s >/dev/null 2>&1 || pw groupadd -n %s\n", PERMS_GROUP, PERMS_GROUP);
    fprintf(f, "pw groupmod operator -m \"$TARGET_USER\"\n");
    fprintf(f, "pw groupmod %s -m \"$TARGET_USER\"\n", PERMS_GROUP);
    fprintf(f, "mkdir -p /etc/devd\n");

    fprintf(f, "cat > %s << 'HELPERSCRIPT'\n", HELPER_SCRIPT);
    fprintf(f, "#!/bin/sh\n");
    fprintf(f, "d=\"$1\"\n");
    fprintf(f, "case \"$d\" in\n");
    fprintf(f, "    ugen*) ;;\n");
    fprintf(f, "    *) exit 0 ;;\n");
    fprintf(f, "esac\n");
    fprintf(f, "ba=$(echo \"$d\" | /usr/bin/sed 's/^ugen//')\n");
    fprintf(f, "/usr/bin/chgrp %s /dev/usb/${ba}.* /dev/$d\n", PERMS_GROUP);
    fprintf(f, "/bin/chmod g+rw /dev/usb/${ba}.* /dev/$d\n");
    fprintf(f, "HELPERSCRIPT\n");
    fprintf(f, "chmod 755 %s\n", HELPER_SCRIPT);
    fprintf(f, "chown root:wheel %s\n", HELPER_SCRIPT);

    fprintf(f, "cat > %s << 'DEVDRULE'\n", RULES_FILE);
    fprintf(f, "notify 100 {\n");
    fprintf(f, "    match \"system\"      \"USB\";\n");
    fprintf(f, "    match \"subsystem\"   \"INTERFACE\";\n");
    fprintf(f, "    match \"type\"        \"ATTACH\";\n");
    fprintf(f, "    match \"vendor\"      \"0x0955\";\n");
    fprintf(f, "    match \"product\"     \"0x7321\";\n");
    fprintf(f, "    action \"%s $ugen\";\n", HELPER_SCRIPT);
    fprintf(f, "};\n");
    fprintf(f, "DEVDRULE\n");
    fprintf(f, "chmod 644 %s\n", RULES_FILE);
    fprintf(f, "pkill -HUP devd 2>/dev/null; true\n");

#else
    fprintf(f, "echo 'Nothing to install on this platform.'\n");
#endif

    fclose(f);
    chmod(path, 0755);
    return path;
}

static int run_direct(const char *script_path)
{
    pid_t pid = fork();
    if (pid < 0) return PERMS_ELEVATE_FAILED;
    if (pid == 0) {
        int devnull = open("/dev/null", O_WRONLY);
        if (devnull >= 0) {
            dup2(devnull, STDOUT_FILENO);
            dup2(devnull, STDERR_FILENO);
            close(devnull);
        }
        execlp("sh", "sh", script_path, (char *)NULL);
        _exit(127);
    }
    int status = 0;
    waitpid(pid, &status, 0);
    if (!WIFEXITED(status)) return PERMS_ELEVATE_FAILED;
    return WEXITSTATUS(status);
}

static int run_via_sudo(const char *script_path, const char *password)
{
    int pfd[2];
    if (pipe(pfd) != 0) return PERMS_ELEVATE_FAILED;

    pid_t pid = fork();
    if (pid < 0) {
        close(pfd[0]);
        close(pfd[1]);
        return PERMS_ELEVATE_FAILED;
    }
    if (pid == 0) {
        dup2(pfd[0], STDIN_FILENO);
        close(pfd[0]);
        close(pfd[1]);
        int devnull = open("/dev/null", O_WRONLY);
        if (devnull >= 0) {
            dup2(devnull, STDOUT_FILENO);
            dup2(devnull, STDERR_FILENO);
            close(devnull);
        }
        execlp("sudo", "sudo", "-S", "-k", "-p", "", "sh", script_path, (char *)NULL);
        _exit(127);
    }

    close(pfd[0]);
    ssize_t written = write(pfd[1], password, strlen(password));
    (void)written;
    written = write(pfd[1], "\n", 1);
    (void)written;
    close(pfd[1]);

    int status = 0;
    waitpid(pid, &status, 0);
    if (!WIFEXITED(status)) return PERMS_ELEVATE_FAILED;
    return WEXITSTATUS(status);
}

static int buf_contains_ci(const char *haystack, size_t haystack_len, const char *needle)
{
    size_t needle_len = strlen(needle);
    if (needle_len == 0 || haystack_len < needle_len) return 0;
    for (size_t i = 0; i + needle_len <= haystack_len; i++) {
        size_t j = 0;
        for (; j < needle_len; j++) {
            char a = haystack[i + j];
            char b = needle[j];
            if (a >= 'A' && a <= 'Z') a += 32;
            if (b >= 'A' && b <= 'Z') b += 32;
            if (a != b) break;
        }
        if (j == needle_len) return 1;
    }
    return 0;
}

static pid_t portable_forkpty(int *out_master)
{
    int master = posix_openpt(O_RDWR | O_NOCTTY);
    if (master < 0) return -1;
    if (grantpt(master) != 0 || unlockpt(master) != 0) {
        close(master);
        return -1;
    }
    char *slave_name_ptr = ptsname(master);
    if (!slave_name_ptr) {
        close(master);
        return -1;
    }
    char slave_name[256];
    snprintf(slave_name, sizeof(slave_name), "%s", slave_name_ptr);

    pid_t pid = fork();
    if (pid < 0) {
        close(master);
        return -1;
    }
    if (pid == 0) {
        close(master);
        setsid();
        int slave = open(slave_name, O_RDWR);
        if (slave < 0) _exit(127);
#ifdef TIOCSCTTY
        ioctl(slave, TIOCSCTTY, (char *)0);
#endif
        dup2(slave, STDIN_FILENO);
        dup2(slave, STDOUT_FILENO);
        dup2(slave, STDERR_FILENO);
        if (slave > STDERR_FILENO) close(slave);
        return 0;
    }

    *out_master = master;
    return pid;
}

static int run_via_su(const char *script_path, const char *password)
{
    int master_fd;
    pid_t pid = portable_forkpty(&master_fd);
    if (pid < 0) return PERMS_ELEVATE_FAILED;

    if (pid == 0) {
        char cmd[700];
        snprintf(cmd, sizeof(cmd), "sh '%s'", script_path);
        execlp("su", "su", "root", "-c", cmd, (char *)NULL);
        _exit(127);
    }

    char acc[2048];
    size_t acc_len = 0;
    int password_sent = 0;
    time_t deadline = time(NULL) + 20;

    for (;;) {
        time_t remaining = deadline - time(NULL);
        if (remaining <= 0) break;

        fd_set fds;
        FD_ZERO(&fds);
        FD_SET(master_fd, &fds);
        struct timeval tv;
        tv.tv_sec = remaining;
        tv.tv_usec = 0;

        int sel = select(master_fd + 1, &fds, NULL, NULL, &tv);
        if (sel <= 0) break;

        char chunk[256];
        ssize_t n = read(master_fd, chunk, sizeof(chunk));
        if (n <= 0) break;

        if (!password_sent) {
            size_t copy = (size_t)n;
            if (acc_len + copy > sizeof(acc)) {
                size_t drop = (acc_len + copy) - sizeof(acc);
                if (drop >= acc_len) { acc_len = 0; }
                else { memmove(acc, acc + drop, acc_len - drop); acc_len -= drop; }
            }
            memcpy(acc + acc_len, chunk, copy);
            acc_len += copy;

            if (buf_contains_ci(acc, acc_len, "assword")) {
                ssize_t written = write(master_fd, password, strlen(password));
                (void)written;
                written = write(master_fd, "\n", 1);
                (void)written;
                password_sent = 1;
                deadline = time(NULL) + 10;
            }
        }
    }

    close(master_fd);
    int status = 0;
    waitpid(pid, &status, 0);
    if (!WIFEXITED(status)) return PERMS_ELEVATE_FAILED;
    if (!password_sent) return PERMS_ELEVATE_FAILED;
    return WEXITSTATUS(status);
}

int perms_run_elevated_script(const char *script_path, const char *password)
{
    if (geteuid() == 0) {
        int rc = run_direct(script_path);
        return (rc == PERMS_ELEVATE_NO_SUDO) ? PERMS_ELEVATE_FAILED : rc;
    }
    if (perms_sudo_available()) {
        return run_via_sudo(script_path, password);
    }
    int rc = run_via_su(script_path, password);
    return (rc == PERMS_ELEVATE_NO_SUDO) ? PERMS_ELEVATE_FAILED : rc;
}

#endif

#ifdef _WIN32

bool perms_supports_piped_elevation(void)
{
    return false;
}

bool perms_sudo_available(void)
{
    return false;
}

void perms_manual_run_hint(const char *script_path, char *buf, size_t bufsz)
{
    (void)script_path;
    snprintf(buf, bufsz,
             "right-click omnircm-cli.exe and choose \"Run as administrator\"");
}

bool perms_is_installed(void)
{
    return wdi_install_is_driver_installed();
}

const char *perms_write_install_script(char *err, size_t errlen)
{
    (void)err; (void)errlen;
    return "(APX driver install -- no script needed on Windows)";
}

int perms_run_elevated_script(const char *script_path, const char *password)
{
    (void)script_path; (void)password;

    if (wdi_install_is_elevated()) {
        int rc = wdi_install_run();
        return (rc == WDI_INSTALL_SUCCESS) ? PERMS_ELEVATE_SUCCESS : PERMS_ELEVATE_FAILED;
    }

    int rc = wdi_install_relaunch_elevated_and_wait();
    if (rc == WDI_INSTALL_SUCCESS) return PERMS_ELEVATE_SUCCESS;
    return PERMS_ELEVATE_FAILED;
}

#endif
