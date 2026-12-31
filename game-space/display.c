// Set Wine's virtual desktop before the game's first process reads it.
// Wine recreates these HKCC values for each wineserver. Don't switch the Mac display.
#include "display-fit.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { max_display_modes = 256 };

struct size { unsigned width, height; };

struct configuration
{
    struct size wanted, maximum, host;
    unsigned count;
    struct size sizes[max_display_modes];
};

static bool dimension(const char **at, unsigned *out)
{
    const char *s = *at;
    unsigned n = 0;
    if (*s == '0') return false;
    while (*s >= '0' && *s <= '9')
    {
        n = n * 10 + *s++ - '0';
        if (n > UINT16_MAX) return false;
    }
    if (n < 100) return false;
    *at = s;
    *out = n;
    return true;
}

static bool parse_size(const char **at, struct size *out)
{
    return dimension(at, &out->width) && *(*at)++ == 'x' && dimension(at, &out->height);
}

static bool parse_sizes(const char *text, struct size *sizes, unsigned *count)
{
    *count = 0;
    do
    {
        if (*count == max_display_modes || !parse_size(&text, sizes + *count)) return false;
        ++*count;
        if (!*text) return true;
    } while (*text++ == ',');
    return false;
}

static struct size fit_mode(struct size host, struct size game, struct size maximum, unsigned dpi)
{
    return (struct size){ np_display_fit(host.width, game.width, maximum.width, dpi),
                          np_display_fit(host.height, game.height, maximum.height, dpi) };
}

#ifndef NP_DISPLAY_TEST
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stddef.h>

#define MODE_BYTES (sizeof(DEVMODEW) - offsetof(DEVMODEW, dmFields))
_Static_assert(MODE_BYTES == 0x94, "Expected Wine DEVMODEW layout");

static bool read_mode(HKEY key, const char *name, DEVMODEW *mode)
{
    DWORD bytes = MODE_BYTES;
    mode->dmSize = sizeof(*mode);
    return !RegGetValueA(key, NULL, name, RRF_RT_REG_BINARY, NULL, &mode->dmFields, &bytes) &&
           bytes == MODE_BYTES && mode->dmPelsWidth && mode->dmPelsHeight;
}

static bool write_mode(HKEY key, const char *name, const DEVMODEW *mode)
{
    return !RegSetValueExA(key, name, 0, REG_BINARY, (const BYTE *)&mode->dmFields, MODE_BYTES);
}

static bool read_dword(HKEY key, const char *name, DWORD *out)
{
    DWORD bytes = sizeof(*out);
    return !RegGetValueA(key, NULL, name, RRF_RT_REG_DWORD, NULL, out, &bytes) && bytes == sizeof(*out);
}

static bool write_modes(HKEY key, const DEVMODEW *modes, DWORD count)
{
    return !RegSetValueExA(key, "ModeCount", 0, REG_DWORD, (const BYTE *)&count, sizeof(count)) &&
           !RegSetValueExA(key, "Modes", 0, REG_BINARY, (const BYTE *)modes, count * sizeof(*modes));
}

static bool same_size(const DEVMODEW *mode, struct size s)
{
    return mode->dmPelsWidth == s.width && mode->dmPelsHeight == s.height;
}

// These are Wine's ordinary virtual game sizes. The driver omits the ones
// above macOS's *scaled* desktop, even when they fit the panel.
static const struct size standard_sizes[] = {
    {640,480}, {800,600}, {1024,768}, {1152,864}, {1280,960}, {1600,1200},
    {960,540}, {1280,720}, {1600,900}, {1920,1080}, {2560,1440}, {2880,1620}, {3200,1800},
    {1440,900}, {1680,1050}, {1920,1200}, {2560,1600}, {1440,960}, {1920,1280},
    {2560,1080}, {1920,800}, {3840,1600}, {1280,1024}, {1280,768}
};

static bool configure(HKEY key, struct configuration *config, bool refresh)
{
    DEVMODEW physical = {0}, current = {0}, previous = {0};
    DWORD dpi, old_count;
    // The Physical record is present only for Wine's virtual modesetting.
    if (!read_mode(key, "Physical", &physical) || !read_mode(key, "Current", &current) ||
        !read_mode(key, "Registry", &previous) || !read_dword(key, "Dpi", &dpi) ||
        !read_dword(key, "ModeCount", &old_count) || !old_count || old_count > 16384) return false;
    struct size host = { physical.dmPelsWidth, physical.dmPelsHeight };
    struct size wanted = config->wanted, maximum = config->maximum;
    if (refresh && !same_size(&physical, config->host)) return false;
    config->host = host;
    struct size selected = fit_mode(host, wanted, maximum, dpi);
    if (!selected.width || !selected.height) return false;
    if (!refresh && (selected.width != wanted.width || selected.height != wanted.height))
        fprintf(stderr, "NotProton: Wine cannot represent %ux%u safely at %lu DPI, using %ux%u\n",
                wanted.width, wanted.height, dpi, selected.width, selected.height);

    DWORD bytes = old_count * sizeof(DEVMODEW);
    DEVMODEW *old = malloc(bytes);
    unsigned count = config->count + sizeof(standard_sizes) / sizeof(*standard_sizes);
    DEVMODEW *modes = calloc(old_count + (count + 1) * 2, sizeof(*modes));
    bool ok = false;
    if (!old || !modes || RegGetValueA(key, NULL, "Modes", RRF_RT_REG_BINARY, NULL, old, &bytes) ||
        bytes != old_count * sizeof(*old)) goto done;

    // Keep traditional game resolutions and color depths. Wine clips native sizes
    // above the scaled desktop, so add those back at the desktop rate and 60 Hz.
    DWORD n = 0;
    for (DWORD i = 0; i < old_count; ++i)
    {
        DEVMODEW *m = old + i;
        if (m->dmSize != sizeof(*m) || m->dmDriverExtra) goto done;
        if (m->dmPelsWidth <= maximum.width && m->dmPelsHeight <= maximum.height &&
            np_display_fits(host.width, m->dmPelsWidth, dpi) && np_display_fits(host.height, m->dmPelsHeight, dpi))
            modes[n++] = *m;
    }
    for (unsigned i = 0; i <= count; ++i)
    {
        struct size s;
        if (i == count) s = selected;
        else if (i < config->count) s = fit_mode(host, config->sizes[i], maximum, dpi);
        else
        {
            s = standard_sizes[i - config->count];
            if (maximum.width < maximum.height) s = (struct size){ s.height, s.width };
            if (s.width > maximum.width || s.height > maximum.height ||
                !np_display_fits(host.width, s.width, dpi) || !np_display_fits(host.height, s.height, dpi)) continue;
        }
        if (!s.width || !s.height) continue;
        DWORD j;
        for (j = 0; j < n; ++j)
            if (same_size(modes + j, s) && modes[j].dmBitsPerPel == physical.dmBitsPerPel) break;
        if (j != n) continue;
        DEVMODEW extra = physical;
        extra.dmPelsWidth = s.width;
        extra.dmPelsHeight = s.height;
        extra.dmFields &= ~DM_POSITION;
        modes[n++] = extra;
        if (extra.dmDisplayFrequency > 60)
        {
            extra.dmDisplayFrequency = 60;
            modes[n++] = extra;
        }
    }

    DEVMODEW desktop = physical;
    desktop.dmPelsWidth = selected.width;
    desktop.dmPelsHeight = selected.height;
    if (!write_modes(key, modes, n) ||
        (!refresh && (!write_mode(key, "Registry", &desktop) || !write_mode(key, "Current", &desktop) ||
                      RegSetValueExA(key, "NotProtonDisplay", 0, REG_BINARY,
                                     (const BYTE *)config, sizeof(*config)))))
    {
        write_modes(key, old, old_count);
        if (!refresh)
        {
            write_mode(key, "Registry", &previous);
            write_mode(key, "Current", &current);
        }
        goto done;
    }
    if (!refresh)
        fprintf(stderr, "NotProton: Windows desktop %ux%u at %lu DPI, Wine host %ux%u\n",
                selected.width, selected.height, dpi, host.width, host.height);
    ok = true;
done:
    free(modes);
    free(old);
    return ok;
}

static bool lock_display(HANDLE mutex)
{
    DWORD result = WaitForSingleObject(mutex, 5000);
    return result == WAIT_OBJECT_0 || result == WAIT_ABANDONED;
}

static const char ready_name[] = "Local\\NotProton.DisplayReady";
static const char video_path[] = "HARDWARE\\DEVICEMAP\\VIDEO";

// Wine always puts the primary at index zero. Check the flags before use,
// since a real display change can also rebuild this map.
static HKEY open_primary(void)
{
    static const char prefix[] = "\\Registry\\Machine\\";
    char path[256];
    DWORD bytes = sizeof(path), flags;
    HKEY key;
    if (RegGetValueA(HKEY_LOCAL_MACHINE, video_path, "\\Device\\Video0", RRF_RT_REG_SZ,
                     NULL, path, &bytes) || strncmp(path, prefix, sizeof(prefix) - 1) ||
        RegOpenKeyExA(HKEY_CURRENT_CONFIG, path + sizeof(prefix) - 1, 0,
                      KEY_QUERY_VALUE | KEY_SET_VALUE, &key)) return NULL;
    if (read_dword(key, "StateFlags", &flags) && (flags & DISPLAY_DEVICE_PRIMARY_DEVICE)) return key;
    RegCloseKey(key);
    return NULL;
}

#include "banner.h"

static bool initialize_video(void)
{
    HKEY key = open_primary();
    if (key)
    {
        RegCloseKey(key);
        return true;
    }
    // Let the worker populate the display map for a cold prefix.
    DISPLAY_DEVICEA device = { .cb = sizeof(device) };
    return EnumDisplayDevicesA(NULL, 0, &device, 0);
}

// When a game changes resolution Wine rebuilds the video map, then reloads
// Modes under display_device_init. Get in line as soon as the map is cleared.
// Do not change the active or saved mode selected by the game on a refresh.
static bool watch(HANDLE mutex)
{
    typedef LONG (WINAPI *set_process_info)(HANDLE, ULONG, void *, ULONG);
    set_process_info set_info = (void *)GetProcAddress(
            GetModuleHandleA("ntdll.dll"), "NtSetInformationProcess");
    HANDLE waits[2] = {NULL, CreateEventA(NULL, FALSE, FALSE, NULL)};
    HANDLE ready = OpenEventA(EVENT_MODIFY_STATE, FALSE, ready_name);
    HKEY video = NULL;
    bool ok = false;
    // ProcessWineMakeProcessSystem gives us a shutdown event. Like steam.exe,
    // the helper must never keep the game's wineserver alive.
    if (!ready || !waits[1] || !set_info ||
        set_info(GetCurrentProcess(), 1000, &waits[0], sizeof(waits[0])) || !waits[0] ||
        !initialize_video() || RegOpenKeyExA(HKEY_LOCAL_MACHINE, video_path, 0, KEY_NOTIFY, &video) ||
        RegNotifyChangeKeyValue(video, FALSE, REG_NOTIFY_CHANGE_LAST_SET, waits[1], TRUE))
        goto done;
    // Let the reader join Wine's desktop before the first mode change.
    // Keep registry notifications live while that thread initializes.
    HANDLE reader = getenv("NOTPROTON_BANNER_SESSION") ?
                    CreateThread(NULL, 0, window_events, ready, 0, NULL) : NULL;
    if (reader) CloseHandle(reader);
    else if (!SetEvent(ready)) goto done;
    for (;;)
    {
        DWORD result = WaitForMultipleObjects(2, waits, FALSE, INFINITE);
        if (result == WAIT_OBJECT_0) { ok = true; break; }
        if (result != WAIT_OBJECT_0 + 1 || !lock_display(mutex)) break;
        LONG status = RegNotifyChangeKeyValue(video, FALSE, REG_NOTIFY_CHANGE_LAST_SET, waits[1], TRUE);
        HKEY key = open_primary();
        if (key)
        {
            // A subsequent launch in this prefix may have replaced the selection.
            struct configuration config;
            DWORD bytes = sizeof(config);
            if (!RegGetValueA(key, NULL, "NotProtonDisplay", RRF_RT_REG_BINARY, NULL, &config, &bytes) &&
                bytes == sizeof(config) && config.count <= max_display_modes)
                configure(key, &config, true);
            RegCloseKey(key);
        }
        ReleaseMutex(mutex);
        if (status) break;
    }
done:
    if (video) RegCloseKey(video);
    if (ready) CloseHandle(ready);
    if (waits[0]) CloseHandle(waits[0]);
    if (waits[1]) CloseHandle(waits[1]);
    return ok;
}

static bool start_watcher(void)
{
    HANDLE ready = CreateEventA(NULL, TRUE, FALSE, ready_name);
    if (!ready) return false;
    bool ok = false;
    if (GetLastError() == ERROR_ALREADY_EXISTS)
        ok = WaitForSingleObject(ready, 15000) == WAIT_OBJECT_0;
    else
    {
        WCHAR path[32768], command[] = L"display.exe --watch";
        DWORD length = GetModuleFileNameW(NULL, path, sizeof(path) / sizeof(*path));
        STARTUPINFOW startup = { .cb = sizeof(startup) };
        PROCESS_INFORMATION process;
        if (length && length < sizeof(path) / sizeof(*path) &&
            CreateProcessW(path, command, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &startup, &process))
        {
            HANDLE waits[] = { ready, process.hProcess };
            CloseHandle(process.hThread);
            ok = WaitForMultipleObjects(2, waits, FALSE, 15000) == WAIT_OBJECT_0;
            CloseHandle(process.hProcess);
        }
    }
    CloseHandle(ready);
    return ok;
}

int main(int argc, char **argv)
{
    struct configuration config = {0};
    bool worker = argc == 2 && !strcmp(argv[1], "--watch");
    if (!worker)
    {
        if (argc != 4) return 2;
        const char *request = argv[1], *limit = argv[2];
        if (!parse_size(&request, &config.wanted) || *request ||
            !parse_size(&limit, &config.maximum) || *limit ||
            !parse_sizes(argv[3], config.sizes, &config.count)) return 2;
    }

    if (!GetProcAddress(GetModuleHandleA("ntdll.dll"), "wine_get_version")) return 1;
    char option[64];
    DWORD bytes = sizeof(option);
    if (RegGetValueA(HKEY_CURRENT_USER, "Software\\Wine\\X11 Driver", "EmulateModeset",
                     RRF_RT_REG_SZ, NULL, option, &bytes) || !option[0] || !strchr("yYtT1", option[0])) return 1;

    HANDLE mutex = CreateMutexA(NULL, FALSE, "display_device_init");
    if (!mutex) return 1;
    bool ok = false;
    if (worker) ok = watch(mutex);
    // Subscribe before changing the desktop. On startup failure no mode was written.
    else if (start_watcher() && lock_display(mutex))
    {
        HKEY key = open_primary();
        ok = key && configure(key, &config, false);
        if (key) RegCloseKey(key);
        ReleaseMutex(mutex);
        // The registry defines the virtual desktop for new clients. Also
        // notify Wine's existing desktop so WindowFromPoint works beyond
        // the edges of the scaled Mac display. Never do this without both
        // EmulateModeset and the Wine-only Physical record checked above.
        if (ok && ChangeDisplaySettingsW(NULL, 0) != DISP_CHANGE_SUCCESSFUL)
            fprintf(stderr, "NotProton: Wine could not refresh its desktop window\n");
    }
    CloseHandle(mutex);
    if (!ok && !worker)
        fprintf(stderr, "NotProton: virtual display unavailable, keeping Wine's desktop\n");
    return ok ? 0 : 1;
}
#endif
