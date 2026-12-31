// The Mac driver owns the transition. Wine's window manager still hit-tests
// topmost windows even when AppKit left them behind on another Space.
#ifndef NP_BANNER_H
#define NP_BANNER_H

#include <stdint.h>

enum { NP_LEAVE, NP_ENTER, NP_EXPAND };
struct np_transition { uint32_t hwnd, action; };

#ifdef _WIN32

struct np_fullscreen {
    HWND game;
    DWORD process;
    unsigned count;
    HWND banners[16];
};

static const UINT banner_flags = SWP_NOACTIVATE | SWP_NOMOVE | SWP_NOSIZE |
                                 SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_ASYNCWINDOWPOS;

static BOOL CALLBACK park_banner(HWND window, LPARAM param)
{
    struct np_fullscreen *s = (struct np_fullscreen *)param;
    DWORD pid;
    if (window == s->game || !GetWindowThreadProcessId(window, &pid) || pid != s->process ||
        GetWindow(window, GW_OWNER) || !IsWindowVisible(window)) return TRUE;
    LONG style = GetWindowLongW(window, GWL_STYLE), ex = GetWindowLongW(window, GWL_EXSTYLE);
    const LONG mask = WS_EX_NOACTIVATE | WS_EX_TOOLWINDOW;
    if ((ex & mask) != mask || !(style & WS_POPUP) || (style & (WS_CAPTION | WS_CHILD))) return TRUE;
    unsigned i = 0;
    while (i < s->count && s->banners[i] != window) ++i;
    // Ordering a window behind the game is insufficient. Wine can still
    // constrain the cursor to that window when AppKit changes Spaces.
    if (i == s->count && i < sizeof(s->banners) / sizeof(s->banners[0]) &&
        SetWindowPos(window, NULL, 0, 0, 0, 0, banner_flags | SWP_HIDEWINDOW))
        s->banners[s->count++] = window;
    return TRUE;
}

static void restore_banners(struct np_fullscreen *s)
{
    while (s->count)
    {
        HWND b = s->banners[--s->count];
        DWORD pid;
        if (GetWindowThreadProcessId(b, &pid) && pid == s->process && !IsWindowVisible(b) &&
            (GetWindowLongW(b, GWL_EXSTYLE) & WS_EX_NOACTIVATE))
            SetWindowPos(b, NULL, 0, 0, 0, 0, banner_flags | SWP_SHOWWINDOW);
    }
    s->game = NULL;
}

// Initialize the Wine input queue before the game enters its Space. Continue
// processing display notifications between events, outside display_device_init.
static bool read_transition(HANDLE in, OVERLAPPED *ov, struct np_transition *event)
{
    DWORD bytes;
    if (ReadFile(in, event, sizeof(*event), &bytes, ov)) return bytes == sizeof(*event);
    if (GetLastError() != ERROR_IO_PENDING) return false;
    for (;;)
    {
        DWORD wait = MsgWaitForMultipleObjects(1, &ov->hEvent, FALSE, INFINITE, QS_ALLINPUT);
        if (wait == WAIT_OBJECT_0)
            return GetOverlappedResult(in, ov, &bytes, FALSE) && bytes == sizeof(*event);
        if (wait != WAIT_OBJECT_0 + 1)
        {
            CancelIo(in);
            GetOverlappedResult(in, ov, &bytes, TRUE);
            return false;
        }
        MSG msg;
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) DispatchMessageW(&msg);
    }
}

static HANDLE open_transitions(void)
{
    WCHAR path[MAX_PATH];
    DWORD length = GetEnvironmentVariableW(L"NOTPROTON_BANNER_SESSION", path, MAX_PATH);
    if (!length || length + 12 >= MAX_PATH) return INVALID_HANDLE_VALUE;
    wcscpy(path + length, L"\\fullscreen");
    return CreateFileW(path, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE |
                       FILE_SHARE_DELETE, NULL, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, NULL);
}

static DWORD WINAPI window_events(void *ready)
{
    HANDLE in = open_transitions();
    if (in == INVALID_HANDLE_VALUE) {
        SetEvent(ready); // The display can still work without banner handling.
        return 1;
    }
    SetProcessDPIAware();
    GetDesktopWindow();
    MSG msg;
    PeekMessageW(&msg, NULL, 0, 0, PM_NOREMOVE);
    OVERLAPPED ov = { .hEvent = CreateEventW(NULL, TRUE, FALSE, NULL) };
    struct np_fullscreen state = {0};
    struct np_transition event;
    SetEvent(ready);
    while (ov.hEvent && read_transition(in, &ov, &event))
    {
        HWND game = (HWND)(uintptr_t)event.hwnd;
        if (event.action == NP_LEAVE)
        {
            if (state.game == game) restore_banners(&state);
            continue;
        }
        DWORD pid;
        if (!game || !GetWindowThreadProcessId(game, &pid) || GetWindow(game, GW_OWNER) ||
            !IsWindowVisible(game)) continue;
        if (state.game != game)
        {
            restore_banners(&state);
            state.game = game;
            state.process = pid;
        }
        EnumWindows(park_banner, (LPARAM)&state);
        // A small borderless renderer needs the Windows desktop rectangle.
        // Using the entire Mac frame here would include the letterbox bars.
        if (event.action == NP_EXPAND && !(GetWindowLongW(game, GWL_STYLE) & WS_CAPTION))
        {
            DEVMODEW current = {0};
            HKEY key = open_primary();
            bool valid = key && read_mode(key, "Current", &current);
            if (key) RegCloseKey(key);
            if (valid)
            {
                SetWindowPos(game, NULL, current.dmPosition.x, current.dmPosition.y,
                             current.dmPelsWidth, current.dmPelsHeight,
                             SWP_NOACTIVATE | SWP_NOZORDER | SWP_NOSENDCHANGING | SWP_ASYNCWINDOWPOS);
            }
        }
        if (getenv("NOTPROTON_GAME_SPACE_TRACE"))
            fprintf(stderr, "game-space: hwnd=%p action=%u parked=%u\n", (void *)game, event.action, state.count);
    }
    restore_banners(&state);
    if (ov.hEvent) CloseHandle(ov.hEvent);
    CloseHandle(in);
    return 0;
}
#endif
#endif
