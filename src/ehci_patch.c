#include "ehci_patch.h"
#include "settings.h"
#include "ehci_patch_script_data.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <sys/stat.h>

#ifdef __linux__
# include <sys/types.h>
# include <sys/wait.h>
#endif

bool ehci_patch_supported(void)
{
#ifdef __linux__
    return true;
#else
    return false;
#endif
}

const char *ehci_patch_script_path(void)
{
#ifndef __linux__
    return NULL;
#else
    static char path[512];
    if (!path[0])
        snprintf(path, sizeof(path), "%s/ehci-rcm-patch.sh", settings_config_dir());

    FILE *f = fopen(path, "wb");
    if (!f) return NULL;
    size_t n = fwrite(EHCI_PATCH_SCRIPT, 1, sizeof(EHCI_PATCH_SCRIPT), f);
    fclose(f);
    if (n != sizeof(EHCI_PATCH_SCRIPT)) return NULL;

    chmod(path, 0755);
    return path;
#endif
}

int ehci_patch_run(const char *password, rcm_log_fn log, void *log_ctx)
{
#ifndef __linux__
    (void)password; (void)log; (void)log_ctx;
    if (log) log("The EHCI patch is only available on Linux.", log_ctx);
    return -1;
#else
    const char *script = ehci_patch_script_path();
    if (!script) {
        if (log) log("[ERROR] Could not write the patch script to disk.", log_ctx);
        return -1;
    }

    bool need_sudo = (geteuid() != 0);
    int status;
    pid_t pid;

    if (password == NULL) {
        pid = fork();
        if (pid == 0) {
            if (need_sudo)
                execlp("sudo", "sudo", "--", script, (char *)NULL);
            else
                execlp(script, script, (char *)NULL);
            _exit(127);
        }
        if (pid < 0) {
            if (log) log("[ERROR] fork() failed.", log_ctx);
            return -1;
        }
        waitpid(pid, &status, 0);
        return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
    }

    int pfd[2] = { -1, -1 }, ofd[2] = { -1, -1 };
    if (pipe(pfd) != 0 || pipe(ofd) != 0) {
        if (log) log("[ERROR] pipe() failed.", log_ctx);
        return -1;
    }

    pid = fork();
    if (pid == 0) {
        dup2(pfd[0], STDIN_FILENO);
        dup2(ofd[1], STDOUT_FILENO);
        dup2(ofd[1], STDERR_FILENO);
        close(pfd[0]); close(pfd[1]);
        close(ofd[0]); close(ofd[1]);
        if (need_sudo)
            execlp("sudo", "sudo", "-S", "-k", "-p", "", "--", script, (char *)NULL);
        else
            execlp(script, script, (char *)NULL);
        _exit(127);
    }
    if (pid < 0) {
        close(pfd[0]); close(pfd[1]); close(ofd[0]); close(ofd[1]);
        if (log) log("[ERROR] fork() failed.", log_ctx);
        return -1;
    }

    close(pfd[0]); close(ofd[1]);
    if (need_sudo) {
        ssize_t r;
        r = write(pfd[1], password, strlen(password)); (void)r;
        r = write(pfd[1], "\n", 1); (void)r;
    }
    close(pfd[1]);

    FILE *out = fdopen(ofd[0], "r");
    if (out) {
        char line[512];
        while (fgets(line, sizeof(line), out)) {
            size_t l = strlen(line);
            while (l > 0 && (line[l - 1] == '\n' || line[l - 1] == '\r')) line[--l] = '\0';
            if (l > 0 && log) log(line, log_ctx);
        }
        fclose(out);
    } else {
        close(ofd[0]);
    }

    waitpid(pid, &status, 0);
    return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
#endif
}
