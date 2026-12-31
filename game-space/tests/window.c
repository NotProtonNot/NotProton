// Interactive smoke test. Run in an isolated Wine prefix with EmulateModeset.
// The first window imitates a short-lived startup banner. The second draws a
// circle and records the Windows coordinates at a grid of cursor positions.
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int moves;
static POINT last;
static LRESULT CALLBACK window_proc(HWND window, UINT msg, WPARAM w, LPARAM l)
{
    switch (msg)
    {
        case WM_MOUSEMOVE:
            last.x = (short)LOWORD(l);
            last.y = (short)HIWORD(l);
            ++moves;
            break;
        case WM_PAINT: {
            PAINTSTRUCT paint;
            HDC dc = BeginPaint(window, &paint);
            RECT r;
            GetClientRect(window, &r);
            SetDCBrushColor(dc, RGB(18, 30, 43));
            FillRect(dc, &r, GetStockObject(DC_BRUSH));
            SelectObject(dc, GetStockObject(DC_BRUSH));
            SetDCBrushColor(dc, RGB(85, 211, 199));
            int x = r.right / 2, y = r.bottom / 2, radius = y / 2;
            Ellipse(dc, x - radius, y - radius, x + radius, y + radius);
            SetDCBrushColor(dc, RGB(255, 202, 107));
            for (int i = 0; i <= 2; i++)
                for (int j = 0; j <= 2; j++) {
                    int cx = 12 + i * (r.right - 24) / 2, cy = 12 + j * (r.bottom - 24) / 2;
                    Ellipse(dc, cx - 8, cy - 8, cx + 9, cy + 9);
                }
            EndPaint(window, &paint);
            return 0;
        }
        case WM_SIZE:
        case WM_MOVE:
            printf("win32 %s %d,%d\n", msg == WM_MOVE ? "move" : "size", (short)LOWORD(l), (short)HIWORD(l));
            break;
        case WM_CLOSE:
            DestroyWindow(window);
            PostQuitMessage(0);
            return 0;
    }
    return DefWindowProcW(window, msg, w, l);
}

static void pump(DWORD duration)
{
    MSG msg;
    DWORD start = GetTickCount();
    do {
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) exit(0);
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        Sleep(5);
    } while (GetTickCount() - start < duration);
}

int main(int argc, char **argv)
{
    setbuf(stdout, NULL);
    SetProcessDPIAware();
    HINSTANCE instance = GetModuleHandleW(NULL);
    WNDCLASSW cls = { .hInstance = instance, .lpfnWndProc = window_proc,
        .lpszClassName = L"NPWindowCheck", .hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW) };
    if (!RegisterClassW(&cls)) return 2;
    POINT saved = {0};
    GetCursorPos(&saved);
    int w = GetSystemMetrics(SM_CXSCREEN), h = GetSystemMetrics(SM_CYSCREEN);
    printf("win32 desktop %d x %d\n", w, h);
    int ticks = argc > 1 ? atoi(argv[1]) : 2500;
    int splash = 0, cursor = 0, windowed = 0, change = 0, border = 0;
    for (int i = 2; i < argc; ++i) {
        if (!strcmp(argv[i], "splash")) splash = 1;
        if (!strcmp(argv[i], "cursor")) cursor = 1;
        if (!strcmp(argv[i], "windowed")) windowed = 1;
        if (!strcmp(argv[i], "switch")) change = 1;
        if (!strcmp(argv[i], "small")) border = 1;
    }
    HWND banner = NULL;
    if (splash) {
        banner = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, cls.lpszClassName,
            L"Startup banner", WS_POPUP | WS_VISIBLE, (w-720)/2, (h-320)/2, 720, 320, NULL, NULL, instance, NULL);
        pump(380);
    }
    HWND game = CreateWindowExW(0, cls.lpszClassName, L"Game Space Test",
        (windowed ? WS_OVERLAPPEDWINDOW : WS_POPUP) | WS_VISIBLE, windowed || border ? (w-960)/2 : 0,
        windowed || border ? (h-600)/2 : 0, windowed || border ? 960 : w, windowed || border ? 600 : h,
        NULL, NULL, instance, NULL);
    if (!game) return 3;
    SetForegroundWindow(game);
    pump(ticks);
    if (banner) DestroyWindow(banner);

    RECT r;
    GetClientRect(game, &r);
    POINT origin = {0};
    ClientToScreen(game, &origin);
    printf("win32 client %ld x %ld at (%ld,%ld), foreground=%d\n",
           r.right, r.bottom, origin.x, origin.y, GetForegroundWindow()==game);
    int failures = 0;
    if (cursor && GetForegroundWindow() == game) {
        for (int y = 0; y <= 2; ++y) {
            for (int x = 0; x <= 2; ++x) {
                if (GetForegroundWindow() != game) return 4;
                int px = 12 + x * (r.right - 24) / 2, py = 12 + y * (r.bottom - 24) / 2;
                moves = 0;
                SetCursorPos(origin.x + px, origin.y + py);
                pump(70);
                POINT pt;
                GetCursorPos(&pt);
                ScreenToClient(game, &pt);
                printf("win32 cursor target (%d,%d) actual (%ld,%ld) last event (%ld,%ld) count %d\n",
                       px, py, pt.x, pt.y, last.x, last.y, moves);
                if (abs(pt.x - px) > 2 || abs(pt.y - py) > 2 ||
                    (moves && (abs(last.x - px) > 2 || abs(last.y - py) > 2))) ++failures;
            }
        }
        SetCursorPos(saved.x, saved.y);
    } else if (cursor) failures++;
    if (change) {
        SetWindowLongW(game, GWL_STYLE, WS_OVERLAPPEDWINDOW | WS_VISIBLE);
        SetWindowPos(game, NULL, 120, 110, 960, 600, SWP_FRAMECHANGED | SWP_NOZORDER);
        pump(1900);
        GetWindowRect(game, &r);
        printf("win32 windowed frame (%ld,%ld) %ld x %ld\n", r.left, r.top, r.right - r.left, r.bottom - r.top);
        SetWindowLongW(game, GWL_STYLE, WS_POPUP | WS_VISIBLE);
        SetWindowPos(game, NULL, 0, 0, w, h, SWP_FRAMECHANGED | SWP_NOZORDER);
        pump(1900);
        GetClientRect(game, &r);
        printf("win32 back to full screen %ld x %ld\n", r.right, r.bottom);
    }
    printf("win32 failures %d\n", failures);
    DestroyWindow(game);
    pump(200);
    return failures ? 5 : 0;
}
