#ifndef _WIN32
#include "term_io.h"

#include <stdio.h>
#include <termios.h>
#include <unistd.h>
#include <sys/ioctl.h>
#include <sys/select.h>

static struct termios g_saved_term;
static bool           g_raw_active = false;

bool term_io_setup(void)
{
    if (tcgetattr(STDIN_FILENO, &g_saved_term) != 0) return false;
    struct termios raw = g_saved_term;
    cfmakeraw(&raw);
    raw.c_lflag |= ISIG;
    if (tcsetattr(STDIN_FILENO, TCSANOW, &raw) != 0) return false;
    g_raw_active = true;
    return true;
}

void term_io_restore(void)
{
    if (!g_raw_active) return;
    g_raw_active = false;
    tcsetattr(STDIN_FILENO, TCSANOW, &g_saved_term);
}

void term_io_get_size(int *cols, int *rows)
{
    struct winsize w;
    *cols = 80; *rows = 24;
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &w) == 0 && w.ws_col > 0) {
        *cols = w.ws_col;
        *rows = w.ws_row;
    }
}

bool term_io_key_ready(int timeout_ms)
{
    fd_set fds;
    FD_ZERO(&fds);
    FD_SET(STDIN_FILENO, &fds);
    struct timeval tv;
    tv.tv_sec  = timeout_ms / 1000;
    tv.tv_usec = (timeout_ms % 1000) * 1000;
    return select(STDIN_FILENO + 1, &fds, NULL, NULL, &tv) > 0;
}

int term_io_read_byte(void)
{
    unsigned char c;
    if (read(STDIN_FILENO, &c, 1) != 1) return -1;
    return (int)c;
}

bool term_io_has_line_drawing(void)
{
    return true;
}

#endif
