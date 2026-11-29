#ifdef _WIN32
#include "term_io.h"

#include <windows.h>
#include <io.h>
#include <stdio.h>

static HANDLE g_hin  = NULL;
static HANDLE g_hout = NULL;
static DWORD  g_saved_in_mode  = 0;
static DWORD  g_saved_out_mode = 0;
static UINT   g_saved_out_cp   = 0;
static bool   g_raw_active     = false;

static unsigned char g_pending[3];
static int           g_pending_len = 0;
static int           g_pending_pos = 0;

static BOOL WINAPI ctrl_handler(DWORD type)
{
    switch (type) {
    case CTRL_C_EVENT:
    case CTRL_BREAK_EVENT:
    case CTRL_CLOSE_EVENT:
    case CTRL_LOGOFF_EVENT:
    case CTRL_SHUTDOWN_EVENT:
        term_io_restore();
        fflush(stdout);
        ExitProcess(1);
        return TRUE;
    default:
        return FALSE;
    }
}

static bool is_wanted_key(const INPUT_RECORD *rec)
{
    if (rec->EventType != KEY_EVENT || !rec->Event.KeyEvent.bKeyDown)
        return false;
    switch (rec->Event.KeyEvent.wVirtualKeyCode) {
    case VK_UP: case VK_DOWN: case VK_LEFT: case VK_RIGHT:
        return true;
    default:
        return rec->Event.KeyEvent.uChar.UnicodeChar != 0;
    }
}

bool term_io_setup(void)
{
    g_hin  = GetStdHandle(STD_INPUT_HANDLE);
    g_hout = GetStdHandle(STD_OUTPUT_HANDLE);
    if (g_hin == INVALID_HANDLE_VALUE || g_hout == INVALID_HANDLE_VALUE)
        return false;

    if (!GetConsoleMode(g_hin, &g_saved_in_mode)) return false;
    if (!GetConsoleMode(g_hout, &g_saved_out_mode)) return false;
    g_saved_out_cp = GetConsoleOutputCP();

    DWORD in_mode = g_saved_in_mode;
    in_mode &= ~(DWORD)(ENABLE_ECHO_INPUT | ENABLE_LINE_INPUT | ENABLE_MOUSE_INPUT | ENABLE_WINDOW_INPUT);
    in_mode |= ENABLE_PROCESSED_INPUT;
    if (!SetConsoleMode(g_hin, in_mode)) return false;

    DWORD out_mode = g_saved_out_mode;
    out_mode |= ENABLE_VIRTUAL_TERMINAL_PROCESSING | DISABLE_NEWLINE_AUTO_RETURN;
    SetConsoleMode(g_hout, out_mode);

    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCtrlHandler(ctrl_handler, TRUE);

    g_pending_len = g_pending_pos = 0;
    g_raw_active = true;
    return true;
}

void term_io_restore(void)
{
    if (!g_raw_active) return;
    g_raw_active = false;
    if (g_hin)  SetConsoleMode(g_hin, g_saved_in_mode);
    if (g_hout) SetConsoleMode(g_hout, g_saved_out_mode);
    if (g_saved_out_cp) SetConsoleOutputCP(g_saved_out_cp);
}

void term_io_get_size(int *cols, int *rows)
{
    *cols = 80; *rows = 24;

    HANDLE hout = GetStdHandle(STD_OUTPUT_HANDLE);
    if (hout == INVALID_HANDLE_VALUE || !hout) return;

    CONSOLE_SCREEN_BUFFER_INFO info;
    if (GetConsoleScreenBufferInfo(hout, &info)) {
        *cols = info.srWindow.Right  - info.srWindow.Left + 1;
        *rows = info.srWindow.Bottom - info.srWindow.Top  + 1;
    }
}

bool term_io_key_ready(int timeout_ms)
{
    if (!g_hin) return false;

    if (g_pending_pos < g_pending_len) return true;

    for (;;) {
        if (WaitForSingleObject(g_hin, (DWORD)timeout_ms) != WAIT_OBJECT_0)
            return false;

        INPUT_RECORD rec;
        DWORD n = 0;
        if (!PeekConsoleInputW(g_hin, &rec, 1, &n) || n == 0)
            continue;

        if (is_wanted_key(&rec)) return true;

        ReadConsoleInputW(g_hin, &rec, 1, &n);
    }
}

int term_io_read_byte(void)
{
    if (!g_hin) return -1;

    if (g_pending_pos < g_pending_len)
        return g_pending[g_pending_pos++];
    
    for (;;) {
        INPUT_RECORD rec;
        DWORD n = 0;
        if (!ReadConsoleInputW(g_hin, &rec, 1, &n) || n == 0)
            return -1;
        if (!is_wanted_key(&rec)) continue;

        switch (rec.Event.KeyEvent.wVirtualKeyCode) {
        case VK_UP:    g_pending[0]=0x1b; g_pending[1]='['; g_pending[2]='A'; break;
        case VK_DOWN:  g_pending[0]=0x1b; g_pending[1]='['; g_pending[2]='B'; break;
        case VK_RIGHT: g_pending[0]=0x1b; g_pending[1]='['; g_pending[2]='C'; break;
        case VK_LEFT:  g_pending[0]=0x1b; g_pending[1]='['; g_pending[2]='D'; break;
        default: {
            WCHAR wc = rec.Event.KeyEvent.uChar.UnicodeChar;
            return (wc < 128) ? (int)(unsigned char)wc : '?';
        }
        }
        g_pending_len = 3;
        g_pending_pos = 1;
        return g_pending[0];
    }
}

bool term_io_has_line_drawing(void)
{
    return false;
}

#endif
