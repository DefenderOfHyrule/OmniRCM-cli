#ifdef _WIN32

#include "tray.h"
#include "compat_win.h"

#include <shellapi.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#define WM_TRAYICON      (WM_APP + 1)
#define WM_TRAY_STOP     (WM_APP + 2)
#define ID_MENU_OPEN     1001
#define ID_MENU_QUIT     1002
#define TIMER_ADD_ICON   1
#define TRAY_CLASS_NAME  "CliTrayWindow"
#define TRAY_ICON_ID     1

static tray_config_t     s_cfg;
static char              s_name[64];
static HANDLE            s_thread;
static HANDLE            s_ready;
static HWND              s_hwnd;
static HICON             s_icon;
static bool              s_icon_is_ours;
static UINT              s_msg_taskbar_created;
static volatile LONG     s_quitting;
static volatile LONG     s_tui_active;
static CRITICAL_SECTION  s_lock;
static bool              s_lock_ready;

bool tray_single_instance(const char *name)
{
    char full[128];
    snprintf(full, sizeof(full), "Local\\%s", name);
    HANDLE h = CreateMutexA(NULL, TRUE, full);
    if (!h) return true;
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        CloseHandle(h);
        return false;
    }

    return true;
}

void tray_detach_console_if_owned(void)
{

    if (!GetConsoleWindow()) return;

    DWORD pids[2];
    if (GetConsoleProcessList(pids, 2) == 1)
        FreeConsole();
}

static HICON make_disc_icon(unsigned rgb)
{
    int sz = GetSystemMetrics(SM_CXSMICON);
    if (sz < 16) sz = 16;

    BITMAPINFO bi;
    memset(&bi, 0, sizeof(bi));
    bi.bmiHeader.biSize        = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth       = sz;
    bi.bmiHeader.biHeight      = -sz;
    bi.bmiHeader.biPlanes      = 1;
    bi.bmiHeader.biBitCount    = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    void *bits = NULL;
    HDC dc = GetDC(NULL);
    HBITMAP color = CreateDIBSection(dc, &bi, DIB_RGB_COLORS, &bits, NULL, 0);
    ReleaseDC(NULL, dc);

    int mask_stride = ((sz + 15) / 16) * 2;
    unsigned char *mask_bits = calloc((size_t)mask_stride * (size_t)sz, 1);
    HBITMAP mask = mask_bits ? CreateBitmap(sz, sz, 1, 1, mask_bits) : NULL;
    free(mask_bits);

    if (!color || !mask || !bits) {
        if (color) DeleteObject(color);
        if (mask)  DeleteObject(mask);
        return NULL;
    }

    const int R = (int)((rgb >> 16) & 0xFF);
    const int G = (int)((rgb >> 8)  & 0xFF);
    const int B = (int)( rgb        & 0xFF);
    const double c     = (sz - 1) / 2.0;
    const double r_out = sz / 2.0 - 0.5;
    const double r_in  = r_out * 0.40;

    uint32_t *px = (uint32_t *)bits;
    for (int y = 0; y < sz; y++) {
        for (int x = 0; x < sz; x++) {
            double dx = x - c, dy = y - c;
            double d  = sqrt(dx * dx + dy * dy);
            double cov = r_out + 0.5 - d;
            if (cov < 0) cov = 0;
            if (cov > 1) cov = 1;
            int a  = (int)(cov * 255.0);
            int pr = R, pg = G, pb = B;
            if (d < r_in) { pr = pg = pb = 245; }
            pr = pr * a / 255;
            pg = pg * a / 255;
            pb = pb * a / 255;
            px[y * sz + x] = ((uint32_t)a << 24) | ((uint32_t)pr << 16) |
                             ((uint32_t)pg << 8)  |  (uint32_t)pb;
        }
    }

    ICONINFO ii;
    memset(&ii, 0, sizeof(ii));
    ii.fIcon    = TRUE;
    ii.hbmMask  = mask;
    ii.hbmColor = color;
    HICON h = CreateIconIndirect(&ii);
    DeleteObject(color);
    DeleteObject(mask);
    return h;
}

static HICON tray_load_icon(void)
{
    s_icon_is_ours = false;

    HICON h = LoadIconA(GetModuleHandleA(NULL), MAKEINTRESOURCEA(1));
    if (h) return h;

    h = make_disc_icon(s_cfg.icon_rgb);
    if (h) { s_icon_is_ours = true; return h; }

    return LoadIconA(NULL, IDI_APPLICATION);
}

static bool tray_add_icon(HWND hwnd)
{
    NOTIFYICONDATAA nid;
    memset(&nid, 0, sizeof(nid));
    nid.cbSize           = sizeof(nid);
    nid.hWnd             = hwnd;
    nid.uID              = TRAY_ICON_ID;
    nid.uFlags           = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    nid.uCallbackMessage = WM_TRAYICON;
    nid.hIcon            = s_icon;
    snprintf(nid.szTip, sizeof(nid.szTip), "%s", s_name);
    return Shell_NotifyIconA(NIM_ADD, &nid) != FALSE;
}

static void tray_remove_icon(HWND hwnd)
{
    NOTIFYICONDATAA nid;
    memset(&nid, 0, sizeof(nid));
    nid.cbSize = sizeof(nid);
    nid.hWnd   = hwnd;
    nid.uID    = TRAY_ICON_ID;
    Shell_NotifyIconA(NIM_DELETE, &nid);
}

static HANDLE spawn_tui(void)
{
    char exe[MAX_PATH];
    DWORD n = GetModuleFileNameA(NULL, exe, sizeof(exe));
    if (n == 0 || n >= sizeof(exe)) return NULL;

    char cmd[MAX_PATH + 4];
    snprintf(cmd, sizeof(cmd), "\"%s\"", exe);

    const char *home = getenv("USERPROFILE");

    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    memset(&si, 0, sizeof(si));
    si.cb = sizeof(si);
    memset(&pi, 0, sizeof(pi));

    if (!CreateProcessA(exe, cmd, NULL, NULL, FALSE, CREATE_NEW_CONSOLE,
                        NULL, (home && home[0]) ? home : NULL, &si, &pi))
        return NULL;

    CloseHandle(pi.hThread);
    return pi.hProcess;
}

static DWORD WINAPI tui_worker(LPVOID arg)
{
    (void)arg;

    EnterCriticalSection(&s_lock);
    if (s_quitting) {
        LeaveCriticalSection(&s_lock);
        s_tui_active = 0;
        return 0;
    }
    if (s_cfg.on_tui_start) s_cfg.on_tui_start();
    HANDLE child = spawn_tui();
    if (!child) {
        if (s_cfg.on_tui_exit) s_cfg.on_tui_exit();
        LeaveCriticalSection(&s_lock);
        s_tui_active = 0;
        return 0;
    }
    LeaveCriticalSection(&s_lock);

    WaitForSingleObject(child, INFINITE);
    CloseHandle(child);

    EnterCriticalSection(&s_lock);
    if (!s_quitting && s_cfg.on_tui_exit) s_cfg.on_tui_exit();
    LeaveCriticalSection(&s_lock);
    s_tui_active = 0;
    return 0;
}

static void open_tui(void)
{
    if (InterlockedCompareExchange(&s_tui_active, 1, 0) != 0) return;
    HANDLE h = CreateThread(NULL, 0, tui_worker, NULL, 0, NULL);
    if (h) CloseHandle(h);
    else   s_tui_active = 0;
}

static void show_menu(HWND hwnd)
{
    HMENU m = CreatePopupMenu();
    if (!m) return;

    char open_txt[96];
    bool busy = s_tui_active != 0;
    snprintf(open_txt, sizeof(open_txt), busy ? "%s is open" : "Open %s", s_name);

    AppendMenuA(m, MF_STRING | (busy ? MF_GRAYED : 0), ID_MENU_OPEN, open_txt);
    SetMenuDefaultItem(m, ID_MENU_OPEN, FALSE);
    AppendMenuA(m, MF_SEPARATOR, 0, NULL);
    AppendMenuA(m, MF_STRING, ID_MENU_QUIT, "Quit");

    POINT pt;
    GetCursorPos(&pt);
    SetForegroundWindow(hwnd);
    TrackPopupMenu(m, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, pt.x, pt.y, 0, hwnd, NULL);
    PostMessageA(hwnd, WM_NULL, 0, 0);
    DestroyMenu(m);
}

static LRESULT CALLBACK tray_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp)
{

    if (s_msg_taskbar_created && msg == s_msg_taskbar_created) {
        if (!tray_add_icon(hwnd))
            SetTimer(hwnd, TIMER_ADD_ICON, 2000, NULL);
        return 0;
    }

    switch (msg) {
    case WM_CREATE:
        if (!tray_add_icon(hwnd))
            SetTimer(hwnd, TIMER_ADD_ICON, 2000, NULL);
        return 0;

    case WM_TIMER:
        if (wp == TIMER_ADD_ICON && tray_add_icon(hwnd))
            KillTimer(hwnd, TIMER_ADD_ICON);
        return 0;

    case WM_TRAYICON:
        switch (LOWORD(lp)) {
        case WM_LBUTTONDBLCLK:
            open_tui();
            break;
        case WM_RBUTTONUP:
        case WM_CONTEXTMENU:
            show_menu(hwnd);
            break;
        }
        return 0;

    case WM_COMMAND:
        if (LOWORD(wp) == ID_MENU_OPEN) {
            open_tui();
        } else if (LOWORD(wp) == ID_MENU_QUIT) {
            tray_remove_icon(hwnd);
            if (s_cfg.on_quit) s_cfg.on_quit();
        }
        return 0;

    case WM_TRAY_STOP:
        DestroyWindow(hwnd);
        return 0;

    case WM_DESTROY:
        KillTimer(hwnd, TIMER_ADD_ICON);
        tray_remove_icon(hwnd);
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

static DWORD WINAPI tray_thread(LPVOID arg)
{
    (void)arg;
    HINSTANCE inst = GetModuleHandleA(NULL);

    s_icon = tray_load_icon();
    s_msg_taskbar_created = RegisterWindowMessageA("TaskbarCreated");

    WNDCLASSEXA wc;
    memset(&wc, 0, sizeof(wc));
    wc.cbSize        = sizeof(wc);
    wc.lpfnWndProc   = tray_wndproc;
    wc.hInstance     = inst;
    wc.lpszClassName = TRAY_CLASS_NAME;
    RegisterClassExA(&wc);

    s_hwnd = CreateWindowExA(WS_EX_TOOLWINDOW, TRAY_CLASS_NAME, s_name, WS_POPUP,
                             0, 0, 0, 0, NULL, NULL, inst, NULL);
    SetEvent(s_ready);
    if (!s_hwnd) return 1;

    MSG m;
    while (GetMessageA(&m, NULL, 0, 0) > 0) {
        TranslateMessage(&m);
        DispatchMessageA(&m);
    }

    s_hwnd = NULL;
    UnregisterClassA(TRAY_CLASS_NAME, inst);
    if (s_icon && s_icon_is_ours) DestroyIcon(s_icon);
    s_icon = NULL;
    return 0;
}

bool tray_start(const tray_config_t *cfg)
{
    if (s_thread) return true;

    if (!s_lock_ready) {
        InitializeCriticalSection(&s_lock);
        s_lock_ready = true;
    }

    s_cfg = *cfg;
    snprintf(s_name, sizeof(s_name), "%s", cfg->app_name ? cfg->app_name : "CLI");
    s_quitting   = 0;
    s_tui_active = 0;
    s_hwnd       = NULL;

    s_ready = CreateEventA(NULL, TRUE, FALSE, NULL);
    if (!s_ready) return false;

    s_thread = CreateThread(NULL, 0, tray_thread, NULL, 0, NULL);
    if (!s_thread) {
        CloseHandle(s_ready);
        s_ready = NULL;
        return false;
    }

    WaitForSingleObject(s_ready, 5000);
    CloseHandle(s_ready);
    s_ready = NULL;

    if (!s_hwnd) {
        WaitForSingleObject(s_thread, 1000);
        CloseHandle(s_thread);
        s_thread = NULL;
        return false;
    }
    return true;
}

void tray_stop(void)
{
    if (!s_thread) return;

    InterlockedExchange(&s_quitting, 1);
    if (s_hwnd) PostMessageA(s_hwnd, WM_TRAY_STOP, 0, 0);
    WaitForSingleObject(s_thread, 3000);
    CloseHandle(s_thread);
    s_thread = NULL;

    EnterCriticalSection(&s_lock);
    LeaveCriticalSection(&s_lock);
}

#endif
