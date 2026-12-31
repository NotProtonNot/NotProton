// Interactive DXGI smoke test for an isolated Wine prefix. No display mode set calls.
// d3d.exe [milliseconds per phase] [splash] [cursor] [modes] [switch|windowed|exclusive|small]
#define WIN32_LEAN_AND_MEAN
#define COBJMACROS
#include <windows.h>
#include <initguid.h>
#include <d3d11.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static HWND game, banner;
static ID3D11Device *device;
static ID3D11DeviceContext *context;
static IDXGISwapChain *chain;
static ID3D11Texture2D *back, *scene;
static uint32_t *upload;
static UINT width, height;
static bool closing;
static POINT last;
static SIZE desktop;
static int moves, banner_moves, frames, failures;
static WNDPROC static_proc;
static int banner_tests, banner_result;

#define CHECK_HR(call) do { HRESULT hr = (call); if (FAILED(hr)) { \
    printf("d3d failure %s 0x%08lx\n", #call, (unsigned long)hr); return false; } } while (0)

static LRESULT CALLBACK banner_proc(HWND window, UINT msg, WPARAM w, LPARAM l)
{
    LRESULT result = CallWindowProcW(static_proc, window, msg, w, l);
    if (msg == WM_NCHITTEST) {
        banner_tests++;
        banner_result = (int)result;
    }
    return result;
}

static LRESULT CALLBACK window_proc(HWND window, UINT msg, WPARAM w, LPARAM l)
{
    if (window == game) {
        switch (msg) {
        case WM_MOUSEMOVE:
            last = (POINT){(short)LOWORD(l), (short)HIWORD(l)};
            moves++;
            break;
        case WM_MOVE:
        case WM_SIZE:
        case WM_DISPLAYCHANGE:
            printf("d3d %s %d,%d\n", msg == WM_MOVE ? "move" : msg == WM_SIZE ? "size" : "display",
                   (short)LOWORD(l), (short)HIWORD(l));
            break;
        case WM_KEYDOWN:
            if (w == VK_ESCAPE) closing = true;
            break;
        case WM_CLOSE:
            closing = true;
            return 0;
        }
    }
    return DefWindowProcW(window, msg, w, l);
}

static bool start(void)
{
    DXGI_SWAP_CHAIN_DESC desc = {
        .BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM, .SampleDesc.Count = 1,
        .BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT, .BufferCount = 2,
        .OutputWindow = game, .Windowed = TRUE, .SwapEffect = DXGI_SWAP_EFFECT_DISCARD
    };
    D3D_FEATURE_LEVEL level;
    CHECK_HR(D3D11CreateDeviceAndSwapChain(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, 0, NULL, 0, D3D11_SDK_VERSION,
                                      &desc, &chain, &device, &level, &context));
    printf("d3d feature level 0x%x\n", (unsigned)level);
    return true;
}

static void list_modes(void)
{
    IDXGIOutput *out;
    UINT count = 0;
    DXGI_FORMAT format = DXGI_FORMAT_R8G8B8A8_UNORM;
    if (FAILED(IDXGISwapChain_GetContainingOutput(chain, &out))) { failures++; return; }
    HRESULT hr = IDXGIOutput_GetDisplayModeList(out, format, 0, &count, NULL);
    DXGI_MODE_DESC *modes = SUCCEEDED(hr) && count ? calloc(count, sizeof(*modes)) : NULL;
    if (modes && SUCCEEDED(IDXGIOutput_GetDisplayModeList(out, format, 0, &count, modes))) {
        printf("d3d DXGI modes");
        for (UINT i = 0; i < count; ++i) {
            if (i && modes[i-1].Width == modes[i].Width && modes[i-1].Height == modes[i].Height) continue;
            printf(" %ux%u", modes[i].Width, modes[i].Height);
        }
        puts("");
    } else failures++;
    free(modes);
    IDXGIOutput_Release(out);
}

static int marker(int i, int size) { return 12 + i * (size - 24) / 2; }

// Generate a square grid, a circle and nine cursor targets once per back buffer size.
// Use a static texture and GPU copies to keep the test independent of shader compilers.
static bool resize(UINT w, UINT h)
{
    if (scene) { ID3D11Texture2D_Release(scene); scene = NULL; }
    free(upload);
    upload = NULL;
    if (back) { ID3D11Texture2D_Release(back); back = NULL; }
    CHECK_HR(IDXGISwapChain_ResizeBuffers(chain, 0, w, h, DXGI_FORMAT_UNKNOWN, 0));
    CHECK_HR(IDXGISwapChain_GetBuffer(chain, 0, &IID_ID3D11Texture2D, (void **)&back));
    D3D11_TEXTURE2D_DESC desc;
    ID3D11Texture2D_GetDesc(back, &desc);
    printf("d3d resize client=%ux%u backbuffer=%ux%u\n", w, h, desc.Width, desc.Height);
    if (desc.Width != w || desc.Height != h || w < 32 || h < 32 || w > 16384 || h > 16384) return false;
    width = w;
    height = h;
    uint32_t *pixels = malloc((size_t)w * h * sizeof(*pixels));
    if (!pixels) return false;
    int radius = (int)min(w, h) / 3;
    for (int y = 0; y < (int)h; y++) {
        for (int x = 0; x < (int)w; x++) {
            int dx = x - (int)w / 2, dy = y - (int)h / 2;
            uint32_t color = (dx % 64 && dy % 64) ? 0xff24170f : 0xff473124;
            if (abs(dx * dx + dy * dy - radius * radius) < 6 * radius) color = 0xffc7d756;
            if (x < 3 || y < 3 || x >= (int)w - 3 || y >= (int)h - 3) color = 0xffeee6da;
            pixels[y * w + x] = color;
        }
    }
    for (int i = 0; i < 3; ++i) for (int j = 0; j < 3; ++j)
        for (int y = -8; y <= 8; ++y) for (int x = -8; x <= 8; ++x)
            if (x * x + y * y <= 64)
                pixels[(marker(i, h) + y) * w + marker(j, w) + x] = 0xff6ac2ff;
    // DXMT requires a bindable texture. A swap chain's private flags are not
    // valid for a normal texture. Fall back to a direct upload if necessary.
    D3D11_TEXTURE2D_DESC texture = {
        .Width = w, .Height = h, .MipLevels = 1, .ArraySize = 1,
        .Format = desc.Format, .SampleDesc.Count = 1, .Usage = D3D11_USAGE_DEFAULT,
        .BindFlags = D3D11_BIND_SHADER_RESOURCE
    };
    D3D11_SUBRESOURCE_DATA data = { .pSysMem = pixels, .SysMemPitch = w * 4, .SysMemSlicePitch = w * h * 4 };
    HRESULT result = ID3D11Device_CreateTexture2D(device, &texture, &data, &scene);
    if (SUCCEEDED(result)) free(pixels);
    else {
        printf("d3d texture 0x%08lx, using direct upload\n", (unsigned long)result);
        upload = pixels;
    }
    return true;
}

static void square(int x, int y, uint32_t color)
{
    if (x < 4 || y < 4 || x + 5 > (int)width || y + 5 > (int)height) return;
    D3D11_BOX box = {x - 4, y - 4, 0, x + 5, y + 5, 1};
    uint32_t pixels[81];
    for (int i = 0; i < 81; i++) pixels[i] = color;
    ID3D11DeviceContext_UpdateSubresource(context, (ID3D11Resource *)back, 0, &box, pixels, 36, 0);
}

static bool pump(DWORD duration)
{
    DWORD start = GetTickCount();
    do {
        MSG msg;
        while (PeekMessageW(&msg, NULL, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) closing = true;
            if (msg.hwnd == banner && msg.message == WM_MOUSEMOVE) banner_moves++;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        if (closing) return false;
        RECT client;
        if (chain && !IsIconic(game) && GetClientRect(game, &client) && client.right > 0 && client.bottom > 0) {
            if ((width != (UINT)client.right || height != (UINT)client.bottom) &&
                !resize(client.right, client.bottom)) return false;
            if (scene)
                ID3D11DeviceContext_CopyResource(context, (ID3D11Resource *)back, (ID3D11Resource *)scene);
            else
                ID3D11DeviceContext_UpdateSubresource(context, (ID3D11Resource *)back, 0, NULL,
                                                     upload, width * 4, width * height * 4);
            int t = abs((int)(GetTickCount() % 2400) - 1200);
            square(12 + t * (width - 24) / 1200, height * 3 / 4, 0xffffb16a);
            square(last.x, last.y, 0xffffffff);
            CHECK_HR(IDXGISwapChain_Present(chain, 1, 0));
            ++frames;
        }
        Sleep(chain ? 1 : 5);
    } while (GetTickCount() - start < duration);
    return true;
}

static bool phase(const char *name, DWORD duration, bool cursor, bool exclusive)
{
    printf("d3d begin %s\n", name);
    if (exclusive) {
        if (!getenv("NOTPROTON_VIRTUAL_DISPLAY") || strcmp(getenv("NOTPROTON_VIRTUAL_DISPLAY"), "1")) {
            puts("d3d exclusive check requires a virtual Wine display");
            return false;
        }
        CHECK_HR(IDXGISwapChain_SetFullscreenState(chain, TRUE, NULL));
    }
    frames = 0;
    if (!pump(duration)) return false;
    RECT rect;
    POINT origin = {0};
    DXGI_SWAP_CHAIN_DESC desc;
    BOOL fullscreen;
    CHECK_HR(IDXGISwapChain_GetDesc(chain, &desc));
    CHECK_HR(IDXGISwapChain_GetFullscreenState(chain, &fullscreen, NULL));
    if (!GetClientRect(game, &rect) || !ClientToScreen(game, &origin)) return false;
    printf("d3d %s frames=%d client=%ldx%ld at (%ld,%ld) swapchain=%ux%u backbuffer=%ux%u "
           "exclusive=%d foreground=%d banner=%d\n", name, frames, rect.right, rect.bottom, origin.x, origin.y,
           desc.BufferDesc.Width, desc.BufferDesc.Height, width, height, fullscreen,
           GetForegroundWindow() == game, IsWindowVisible(banner));
    if (!frames || rect.right != (LONG)width || rect.bottom != (LONG)height ||
        desc.BufferDesc.Width != width || desc.BufferDesc.Height != height || !!fullscreen != exclusive) failures++;
    bool full = strcmp(name, "windowed") != 0;
    if (!full && (rect.right != min(960, desktop.cx - 80) || rect.bottom != min(600, desktop.cy - 80))) {
        puts("d3d windowed client size mismatch");
        failures++;
    }
    if (full && (origin.x || origin.y || rect.right != desktop.cx || rect.bottom != desktop.cy)) {
        printf("d3d expected fullscreen client %ldx%ld at (0,0)\n", desktop.cx, desktop.cy);
        failures++;
    }
    if (banner && !!IsWindowVisible(banner) == full) {
        printf("d3d expected banner %s in %s mode\n", full ? "hidden" : "visible", name);
        failures++;
    }
    if (!cursor) return true;
    for (int y = 0; y < 3; ++y) for (int x = 0; x < 3; ++x) {
        if (GetForegroundWindow() != game) { puts("d3d skipped cursor: no focus"); failures++; return true; }
        int px = marker(x, width), py = marker(y, height);
        POINT before;
        if (!GetCursorPos(&before)) return false;
        moves = banner_moves = banner_tests = banner_result = 0;
        if (!SetCursorPos(origin.x + px, origin.y + py) || !pump(80)) return false;
        POINT point;
        if (!GetCursorPos(&point)) return false;
        int tests = banner_tests, result = banner_result;
        HWND hit = WindowFromPoint(point);
        bool moved = point.x != before.x || point.y != before.y;
        if (!ScreenToClient(game, &point)) return false;
        printf("d3d cursor target (%d,%d) actual (%ld,%ld) last event (%ld,%ld) count %d "
               "banner_moves=%d banner_tests=%d result=%d hit=%s\n",
               px, py, point.x, point.y, last.x, last.y, moves, banner_moves, tests, result,
               hit == game ? "game" : banner && hit == banner ? "banner" : "other");
        if (labs(point.x - px) > 2 || labs(point.y - py) > 2 ||
            (full && (hit != game || (moved && !moves) || banner_moves)) ||
            (moves && (labs(last.x - px) > 2 || labs(last.y - py) > 2))) failures++;
    }
    return true;
}

int main(int argc, char **argv)
{
    setbuf(stdout, NULL);
    SetProcessDPIAware();
    DWORD ms = argc > 1 ? (DWORD)atoi(argv[1]) : 1800;
    if (!ms || ms > 60000) return 2;
    bool splash = false, change = false, cursor = false, modes = false;
    bool windowed = false, small = false, exclusive = false;
    for (int i = 2; i < argc; ++i) {
        if (!strcmp(argv[i], "splash")) splash = true;
        else if (!strcmp(argv[i], "cursor")) cursor = true;
        else if (!strcmp(argv[i], "modes")) modes = true;
        else if (!strcmp(argv[i], "switch")) change = windowed = true;
        else if (!strcmp(argv[i], "windowed")) windowed = true;
        else if (!strcmp(argv[i], "small")) small = true;
        else if (!strcmp(argv[i], "exclusive")) exclusive = true;
        else return 2;
    }
    HINSTANCE instance = GetModuleHandleW(NULL);
    WNDCLASSW cls = { .hInstance = instance, .lpfnWndProc = window_proc,
        .lpszClassName = L"NPDirect3DTest", .hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW) };
    if (!RegisterClassW(&cls)) return 3;
    int w = GetSystemMetrics(SM_CXSCREEN), h = GetSystemMetrics(SM_CYSCREEN);
    desktop = (SIZE){w, h};
    printf("d3d desktop %dx%d\n", w, h);
    POINT saved = {0};
    if (cursor && !GetCursorPos(&saved)) return 3;
    if (splash) {
        banner = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE | WS_EX_TOPMOST,
            L"STATIC", L"Startup banner", WS_POPUP | WS_VISIBLE | SS_CENTER | SS_CENTERIMAGE,
            (w - 720) / 2, (h - 300) / 2, 720, 300, NULL, NULL, instance, NULL);
        if (!banner || !pump(390)) return 3;
        static_proc = (WNDPROC)SetWindowLongPtrW(banner, GWLP_WNDPROC, (LONG_PTR)banner_proc);
        if (!static_proc) return 3;
    }
    RECT rect = {0, 0, small || windowed ? min(960, w - 80) : w, small || windowed ? min(600, h - 80) : h};
    DWORD style = (windowed ? WS_OVERLAPPEDWINDOW : WS_POPUP) | WS_VISIBLE;
    AdjustWindowRect(&rect, style, FALSE);
    game = CreateWindowExW(0, cls.lpszClassName, L"Game Space D3D11", style,
        (w - rect.right + rect.left) / 2, (h - rect.bottom + rect.top) / 2,
        rect.right - rect.left, rect.bottom - rect.top, NULL, NULL, instance, NULL);
    if (!game) return 3;
    SetForegroundWindow(game);
    bool ok = start();
    if (ok && modes) list_modes();
    if (ok && windowed) ok = phase("windowed", ms, cursor, false);
    if (ok && change) {
        SetWindowLongW(game, GWL_STYLE, WS_POPUP | WS_VISIBLE);
        ok = SetWindowPos(game, NULL, 0, 0, w, h, SWP_FRAMECHANGED | SWP_NOZORDER);
    }
    if (ok && (change || (!windowed && !exclusive))) ok = phase("borderless", ms, cursor, false);
    if (ok && (change || exclusive)) ok = phase("exclusive", ms, cursor, true);
    if (chain) {
        BOOL full = FALSE;
        if (SUCCEEDED(IDXGISwapChain_GetFullscreenState(chain, &full, NULL)) && full)
            IDXGISwapChain_SetFullscreenState(chain, FALSE, NULL);
    }
    if (ok && change) {
        SetWindowLongW(game, GWL_STYLE, style);
        ok = SetWindowPos(game, NULL, (w - rect.right + rect.left) / 2, (h - rect.bottom + rect.top) / 2,
                          rect.right - rect.left, rect.bottom - rect.top, SWP_FRAMECHANGED | SWP_NOZORDER) &&
             phase("windowed", ms, false, false);
    }
    if (cursor && GetForegroundWindow() == game) SetCursorPos(saved.x, saved.y);
    free(upload);
    if (scene) ID3D11Texture2D_Release(scene);
    if (back) ID3D11Texture2D_Release(back);
    if (chain) IDXGISwapChain_Release(chain);
    if (context) ID3D11DeviceContext_Release(context);
    if (device) ID3D11Device_Release(device);
    if (banner) DestroyWindow(banner);
    DestroyWindow(game);
    printf("d3d failures %d\n", failures + (!ok && !closing));
    return closing ? 0 : !ok || failures ? 5 : 0;
}
