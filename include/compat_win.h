#ifndef COMPAT_WIN_H
#define COMPAT_WIN_H

#ifdef _WIN32

#include <ctype.h>
#include <direct.h>
#include <time.h>
#include <windows.h>

#define mkdir(path, mode) _mkdir(path)

static __inline int usleep(unsigned int usec)
{
    Sleep((DWORD)(usec / 1000));
    return 0;
}

#define FNM_CASEFOLD 1
#define FNM_NOMATCH  1

static __inline int fnmatch(const char *pattern, const char *string, int flags)
{
    (void)flags;
    const char *p = pattern, *s = string;
    const char *star_p = NULL, *star_s = NULL;
    while (*s) {
        if (*p == '?' || toupper((unsigned char)*p) ==
                         toupper((unsigned char)*s)) {
            p++; s++;
        } else if (*p == '*') {
            star_p = p++; star_s = s;
        } else if (star_p) {
            p = star_p + 1; s = ++star_s;
        } else {
            return FNM_NOMATCH;
        }
    }
    while (*p == '*') p++;
    return *p == '\0' ? 0 : FNM_NOMATCH;
}

static __inline struct tm *localtime_r(const time_t *t, struct tm *out)
{
    struct tm *r = localtime(t);
    if (r) *out = *r;
    return r ? out : NULL;
}

#endif
#endif
