#include "autostart.h"
#include "compat_win.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>

#if defined(__linux__)
#  define AUTOSTART_LINUX 1
#  include <unistd.h>
#elif defined(__APPLE__)
#  define AUTOSTART_MACOS 1
#  include <mach-o/dyld.h>
#  include <unistd.h>
#elif defined(_WIN32)
#  define AUTOSTART_WINDOWS 1
#  include <windows.h>
#endif

static void mkdir_p(const char *path)
{
    char buf[1024];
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

static bool get_exe_path(char *buf, size_t bufsz)
{
#if defined(AUTOSTART_LINUX)
    ssize_t n = readlink("/proc/self/exe", buf, bufsz - 1);
    if (n <= 0) return false;
    buf[n] = '\0';
    return true;
#elif defined(AUTOSTART_MACOS)
    uint32_t size = (uint32_t)bufsz;
    char tmp[2048];
    uint32_t tmp_size = sizeof(tmp);
    if (_NSGetExecutablePath(tmp, &tmp_size) != 0) return false;
    char *resolved = realpath(tmp, NULL);
    if (!resolved) return false;
    snprintf(buf, bufsz, "%s", resolved);
    free(resolved);
    (void)size;
    return true;
#elif defined(AUTOSTART_WINDOWS)
    DWORD n = GetModuleFileNameA(NULL, buf, (DWORD)bufsz);
    return n > 0 && n < bufsz;
#else
    (void)buf; (void)bufsz;
    return false;
#endif
}

#if defined(AUTOSTART_LINUX)

static const char *desktop_file_path(void)
{
    static char path[1024];
    if (path[0]) return path;
    const char *h = getenv("HOME");
    if (!h) h = "/tmp";
    snprintf(path, sizeof(path), "%s/.config/autostart/omnircm-cli.desktop", h);
    return path;
}

bool autostart_is_enabled(void)
{
    struct stat st;
    return stat(desktop_file_path(), &st) == 0;
}

bool autostart_set(bool enable, char *err, size_t errlen)
{
    const char *path = desktop_file_path();

    if (!enable) {
        remove(path);
        return true;
    }

    char exe[1024];
    if (!get_exe_path(exe, sizeof(exe))) {
        if (err) snprintf(err, errlen, "Could not determine the path to this executable.");
        return false;
    }

    char dir[1024];
    snprintf(dir, sizeof(dir), "%s", path);
    char *slash = strrchr(dir, '/');
    if (slash) *slash = '\0';
    mkdir_p(dir);

    FILE *f = fopen(path, "w");
    if (!f) {
        if (err) snprintf(err, errlen, "Could not write %s", path);
        return false;
    }
    fprintf(f, "[Desktop Entry]\n");
    fprintf(f, "Type=Application\n");
    fprintf(f, "Name=OmniRCM-cli\n");
    fprintf(f, "Comment=Headless RCM auto-inject daemon (omnircm-cli --daemon)\n");
    fprintf(f, "Exec=\"%s\" --daemon\n", exe);
    fprintf(f, "Terminal=false\n");
    fprintf(f, "Hidden=false\n");
    fprintf(f, "NoDisplay=false\n");
    fprintf(f, "X-GNOME-Autostart-enabled=true\n");
    fclose(f);
    chmod(path, 0644);
    return true;
}

#elif defined(AUTOSTART_MACOS)

static const char *plist_path(void)
{
    static char path[1024];
    if (path[0]) return path;
    const char *h = getenv("HOME");
    if (!h) h = "/tmp";
    snprintf(path, sizeof(path), "%s/Library/LaunchAgents/com.omnircm-cli.daemon.plist", h);
    return path;
}

bool autostart_is_enabled(void)
{
    struct stat st;
    return stat(plist_path(), &st) == 0;
}

bool autostart_set(bool enable, char *err, size_t errlen)
{
    const char *path = plist_path();

    if (!enable) {
        remove(path);
        return true;
    }

    char exe[1024];
    if (!get_exe_path(exe, sizeof(exe))) {
        if (err) snprintf(err, errlen, "Could not determine the path to this executable.");
        return false;
    }

    char dir[1024];
    snprintf(dir, sizeof(dir), "%s", path);
    char *slash = strrchr(dir, '/');
    if (slash) *slash = '\0';
    mkdir_p(dir);

    FILE *f = fopen(path, "w");
    if (!f) {
        if (err) snprintf(err, errlen, "Could not write %s", path);
        return false;
    }
    fprintf(f, "<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n");
    fprintf(f, "<!DOCTYPE plist PUBLIC \"-//Apple//DTD PLIST 1.0//EN\"\n");
    fprintf(f, "    \"http://www.apple.com/DTDs/PropertyList-1.0.dtd\">\n");
    fprintf(f, "<plist version=\"1.0\">\n");
    fprintf(f, "<dict>\n");
    fprintf(f, "    <key>Label</key><string>com.omnircm-cli.daemon</string>\n");
    fprintf(f, "    <key>ProgramArguments</key>\n");
    fprintf(f, "    <array>\n");
    fprintf(f, "        <string>%s</string>\n", exe);
    fprintf(f, "        <string>--daemon</string>\n");
    fprintf(f, "    </array>\n");
    fprintf(f, "    <key>RunAtLoad</key><true/>\n");
    fprintf(f, "</dict>\n");
    fprintf(f, "</plist>\n");
    fclose(f);
    return true;
}

#elif defined(AUTOSTART_WINDOWS)

#include <shellapi.h>

#define AUTOSTART_TASK_NAME "OmniRCM-cli"
#define AUTOSTART_REG_KEY   "Software\\Microsoft\\Windows\\CurrentVersion\\Run"
#define AUTOSTART_REG_VALUE "OmniRCM-cli"

static bool win_run_hidden(const char *cmd, int *exit_code, char *out, size_t outsz)
{
    char tmp_dir[MAX_PATH];
    char out_path[MAX_PATH + 32];
    GetTempPathA(sizeof(tmp_dir), tmp_dir);
    snprintf(out_path, sizeof(out_path), "%somnircm-cli-cmdout.txt", tmp_dir);

    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    memset(&pi, 0, sizeof(pi));

    char cmdline[2048];
    snprintf(cmdline, sizeof(cmdline), "cmd.exe /c %s > \"%s\" 2>&1", cmd, out_path);

    if (!CreateProcessA(NULL, cmdline, NULL, NULL, FALSE, CREATE_NO_WINDOW,
                         NULL, NULL, &si, &pi))
        return false;

    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    if (exit_code) *exit_code = (int)code;

    if (out && outsz) {
        out[0] = '\0';
        FILE *f = fopen(out_path, "r");
        if (f) {
            size_t n = fread(out, 1, outsz - 1, f);
            out[n] = '\0';
            for (char *p = out; *p; p++)
                if (*p == '\r' || *p == '\n') *p = ' ';
            char *end = out + strlen(out);
            while (end > out && end[-1] == ' ') *--end = '\0';
            fclose(f);
        }
    }
    remove(out_path);
    return true;
}

static void remove_legacy_run_key(void)
{
    HKEY key;
    if (RegOpenKeyExA(HKEY_CURRENT_USER, AUTOSTART_REG_KEY, 0, KEY_SET_VALUE, &key) != ERROR_SUCCESS)
        return;
    RegDeleteValueA(key, AUTOSTART_REG_VALUE);
    RegCloseKey(key);
}

static bool win_write_task_xml(const char *path, const char *utf8)
{
    FILE *f = fopen(path, "wb");
    if (!f) return false;
    unsigned char bom[2] = { 0xFF, 0xFE };
    fwrite(bom, 1, 2, f);
    for (const unsigned char *p = (const unsigned char *)utf8; *p; p++) {
        unsigned char pair[2] = { *p, 0x00 };
        fwrite(pair, 1, 2, f);
    }
    fclose(f);
    return true;
}

static void xml_escape(const char *in, char *out, size_t outsz)
{
    size_t o = 0;
    for (; *in && o + 6 < outsz; in++) {
        const char *rep = NULL;
        switch (*in) {
        case '&': rep = "&amp;"; break;
        case '<': rep = "&lt;";  break;
        case '>': rep = "&gt;";  break;
        default: break;
        }
        if (rep) { size_t n = strlen(rep); memcpy(out + o, rep, n); o += n; }
        else     { out[o++] = *in; }
    }
    out[o] = '\0';
}

static bool win_headless_conhost(char *out, size_t outsz)
{
    typedef LONG (WINAPI *rtl_get_version_t)(OSVERSIONINFOW *);
    HMODULE nt = GetModuleHandleA("ntdll.dll");
    rtl_get_version_t get_ver = nt
        ? (rtl_get_version_t)(void *)GetProcAddress(nt, "RtlGetVersion") : NULL;
    if (!get_ver) return false;

    OSVERSIONINFOW vi;
    memset(&vi, 0, sizeof(vi));
    vi.dwOSVersionInfoSize = sizeof(vi);
    if (get_ver(&vi) != 0) return false;
    if (vi.dwMajorVersion < 10) return false;
    if (vi.dwMajorVersion == 10 && vi.dwBuildNumber < 17763) return false;

    char sys[MAX_PATH];
    UINT n = GetSystemDirectoryA(sys, sizeof(sys));
    if (n == 0 || n >= sizeof(sys)) return false;

    snprintf(out, outsz, "%s\\conhost.exe", sys);
    return GetFileAttributesA(out) != INVALID_FILE_ATTRIBUTES;
}

bool autostart_is_enabled(void)
{
    char cmd[256];
    snprintf(cmd, sizeof(cmd), "schtasks /query /tn \"%s\"", AUTOSTART_TASK_NAME);
    int code = 1;
    if (!win_run_hidden(cmd, &code, NULL, 0)) return false;
    return code == 0;
}

int autostart_create_task_elevated(void)
{
    char exe[1024];
    if (!get_exe_path(exe, sizeof(exe))) return 1;

    char user[256];
    DWORD user_len = sizeof(user);
    if (!GetUserNameA(user, &user_len)) {
        const char *envuser = getenv("USERNAME");
        snprintf(user, sizeof(user), "%s", envuser ? envuser : "");
    }
    const char *computer = getenv("COMPUTERNAME");

    char userid[512];
    if (computer && computer[0])
        snprintf(userid, sizeof(userid), "%s\\%s", computer, user);
    else
        snprintf(userid, sizeof(userid), "%s", user);

    char exe_x[2048], user_x[1024];
    xml_escape(exe,    exe_x,  sizeof(exe_x));
    xml_escape(userid, user_x, sizeof(user_x));

    char command[2048], arguments[2200];
    char conhost[MAX_PATH], conhost_x[2048];
    if (win_headless_conhost(conhost, sizeof(conhost))) {
        xml_escape(conhost, conhost_x, sizeof(conhost_x));
        snprintf(command,   sizeof(command),   "%s", conhost_x);
        snprintf(arguments, sizeof(arguments), "--headless \"%s\" --daemon", exe_x);
    } else {
        snprintf(command,   sizeof(command),   "%s", exe_x);
        snprintf(arguments, sizeof(arguments), "--daemon");
    }

    char xml[6144];
    snprintf(xml, sizeof(xml),
        "<?xml version=\"1.0\" encoding=\"UTF-16\"?>\n"
        "<Task version=\"1.2\" xmlns=\"http://schemas.microsoft.com/windows/2004/02/mit/task\">\n"
        "  <Triggers><LogonTrigger><Enabled>true</Enabled><UserId>%s</UserId></LogonTrigger></Triggers>\n"
        "  <Principals><Principal id=\"Author\">\n"
        "    <UserId>%s</UserId>\n"
        "    <LogonType>InteractiveToken</LogonType>\n"
        "    <RunLevel>LeastPrivilege</RunLevel>\n"
        "  </Principal></Principals>\n"
        "  <Settings>\n"
        "    <MultipleInstancesPolicy>IgnoreNew</MultipleInstancesPolicy>\n"
        "    <DisallowStartIfOnBatteries>false</DisallowStartIfOnBatteries>\n"
        "    <StopIfGoingOnBatteries>false</StopIfGoingOnBatteries>\n"
        "    <StartWhenAvailable>true</StartWhenAvailable>\n"
        "    <ExecutionTimeLimit>PT0S</ExecutionTimeLimit>\n"
        "    <Hidden>true</Hidden>\n"
        "  </Settings>\n"
        "  <Actions>\n"
        "    <Exec><Command>\"%s\"</Command><Arguments>%s</Arguments></Exec>\n"
        "  </Actions>\n"
        "</Task>\n", user_x, user_x, command, arguments);

    char tmp_dir[MAX_PATH];
    char xml_path[MAX_PATH + 32];
    GetTempPathA(sizeof(tmp_dir), tmp_dir);
    snprintf(xml_path, sizeof(xml_path), "%somnircm-cli-task.xml", tmp_dir);

    if (!win_write_task_xml(xml_path, xml)) return 1;

    char del_cmd[256];
    snprintf(del_cmd, sizeof(del_cmd), "schtasks /delete /tn \"%s\" /f", AUTOSTART_TASK_NAME);
    win_run_hidden(del_cmd, NULL, NULL, 0);

    char cmd[MAX_PATH + 128];
    snprintf(cmd, sizeof(cmd), "schtasks /create /tn \"%s\" /xml \"%s\" /f",
             AUTOSTART_TASK_NAME, xml_path);
    int code = 1;
    bool ran = win_run_hidden(cmd, &code, NULL, 0);
    remove(xml_path);

    return (ran && code == 0) ? 0 : 1;
}

int autostart_remove_task_elevated(void)
{
    char cmd[256];
    snprintf(cmd, sizeof(cmd), "schtasks /delete /tn \"%s\" /f", AUTOSTART_TASK_NAME);
    win_run_hidden(cmd, NULL, NULL, 0);
    return 0;
}

static bool win_relaunch_elevated(const char *arg, char *err, size_t errlen)
{
    char exe[1024];
    if (!get_exe_path(exe, sizeof(exe))) {
        if (err) snprintf(err, errlen, "Could not determine the path to this executable.");
        return false;
    }

    SHELLEXECUTEINFOA sei;
    memset(&sei, 0, sizeof(sei));
    sei.cbSize = sizeof(sei);
    sei.fMask = SEE_MASK_NOCLOSEPROCESS;
    sei.lpVerb = "runas";
    sei.lpFile = exe;
    sei.lpParameters = arg;
    sei.nShow = SW_HIDE;

    if (!ShellExecuteExA(&sei)) {
        if (err) {
            if (GetLastError() == ERROR_CANCELLED)
                snprintf(err, errlen, "The UAC prompt was declined.");
            else
                snprintf(err, errlen, "Could not show the UAC prompt.");
        }
        return false;
    }
    if (!sei.hProcess) {
        if (err) snprintf(err, errlen, "Could not show the UAC prompt.");
        return false;
    }

    WaitForSingleObject(sei.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(sei.hProcess, &code);
    CloseHandle(sei.hProcess);

    if (code != 0) {
        if (err) snprintf(err, errlen, "Elevated setup failed (code %lu).", (unsigned long)code);
        return false;
    }
    return true;
}

bool autostart_set(bool enable, char *err, size_t errlen)
{
    remove_legacy_run_key();
    return win_relaunch_elevated(
        enable ? "--create-autostart-task" : "--remove-autostart-task", err, errlen);
}

#else

bool autostart_is_enabled(void) { return false; }

bool autostart_set(bool enable, char *err, size_t errlen)
{
    (void)enable;
    if (err) snprintf(err, errlen,
        "Launch-on-boot isn't implemented for this platform yet "
        "(no systemd/XDG-autostart or launchd equivalent wired up here).");
    return false;
}

#endif
