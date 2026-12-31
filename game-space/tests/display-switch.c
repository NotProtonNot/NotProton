// Optional Windows integration test. Use a disposable Wine prefix with
// EmulateModeset=y. Run display.exe first, then this program immediately
// with --scratch and the same comma-separated list from game-watch --resolution.
// No window or GPU is required. The test only switches Wine's virtual display.
#define NP_DISPLAY_TEST
#include "../display.c"
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stddef.h>

static bool same_mode(const DEVMODEW *mode, struct size s)
{
    return mode->dmPelsWidth == s.width && mode->dmPelsHeight == s.height;
}

static bool load_settings(struct configuration *config, DWORD *dpi)
{
    DISPLAY_DEVICEA dev = { .cb = sizeof(dev) };
    static const char prefix[] = "\\Registry\\Machine\\";
    char option[64];
    DWORD bytes = sizeof(option);
    if (!GetProcAddress(GetModuleHandleA("ntdll.dll"), "wine_get_version") ||
        RegGetValueA(HKEY_CURRENT_USER, "Software\\Wine\\X11 Driver", "EmulateModeset",
                     RRF_RT_REG_SZ, NULL, option, &bytes) || strcmp(option, "y")) return false;
    HANDLE ready = OpenEventA(SYNCHRONIZE, FALSE, "Local\\NotProton.DisplayReady");
    if (!ready || WaitForSingleObject(ready, 0) != WAIT_OBJECT_0) return false;
    for (DWORD i = 0; EnumDisplayDevicesA(NULL, i, &dev, 0); ++i)
    {
        if (!(dev.StateFlags & DISPLAY_DEVICE_PRIMARY_DEVICE)) continue;
        if (strncmp(dev.DeviceKey, prefix, sizeof(prefix) - 1)) return false;
        const char *key = dev.DeviceKey + sizeof(prefix) - 1;
        bytes = sizeof(*config);
        if (RegGetValueA(HKEY_CURRENT_CONFIG, key, "NotProtonDisplay", RRF_RT_REG_BINARY,
                         NULL, config, &bytes) || bytes != sizeof(*config)) return false;
        bytes = sizeof(*dpi);
        if (RegGetValueA(HKEY_CURRENT_CONFIG, key, "Dpi", RRF_RT_REG_DWORD,
                         NULL, dpi, &bytes) || !*dpi) return false;
        DEVMODEW physical = {0};
        bytes = sizeof(physical) - offsetof(DEVMODEW, dmFields);
        return !RegGetValueA(HKEY_CURRENT_CONFIG, key, "Physical", RRF_RT_REG_BINARY,
                             NULL, &physical.dmFields, &bytes) && same_mode(&physical, config->host);
    }
    return false;
}

static bool check_modes(struct configuration *config, DWORD dpi, struct size current)
{
    DEVMODEW mode = { .dmSize = sizeof(mode) };
    struct size desktop = fit_mode(config->host, config->wanted, config->maximum, dpi);
    if (!EnumDisplaySettingsW(NULL, ENUM_CURRENT_SETTINGS, &mode) || !same_mode(&mode, current) ||
        !EnumDisplaySettingsW(NULL, ENUM_REGISTRY_SETTINGS, &mode) || !same_mode(&mode, desktop) ||
        GetSystemMetrics(SM_CXSCREEN) != (int)current.width || GetSystemMetrics(SM_CYSCREEN) != (int)current.height)
        return false;

    bool seen[max_display_modes] = {0};
    for (DWORD i = 0; EnumDisplaySettingsW(NULL, i, &mode); ++i)
    {
        if (!np_display_fits(config->host.width, mode.dmPelsWidth, dpi) ||
            !np_display_fits(config->host.height, mode.dmPelsHeight, dpi)) return false;
        if (mode.dmBitsPerPel != 32) continue;
        for (unsigned j = 0; j < config->count; ++j)
        {
            struct size size = fit_mode(config->host, config->sizes[j], config->maximum, dpi);
            if (same_mode(&mode, size)) seen[j] = true;
        }
    }
    for (unsigned j = 0; j < config->count; ++j)
        if (!seen[j]) return false;
    return true;
}

int main(int argc, char **argv)
{
    struct size sizes[max_display_modes];
    struct configuration config;
    DWORD dpi;
    unsigned count;
    SetProcessDPIAware();
    if (argc != 3 || strcmp(argv[1], "--scratch") || !parse_sizes(argv[2], sizes, &count) ||
        !load_settings(&config, &dpi) || config.count != count ||
        memcmp(config.sizes, sizes, count * sizeof(*sizes)))
    {
        fprintf(stderr, "Expected --scratch and the mode list of an active display.exe test session\n");
        return 2;
    }
    struct size initial = fit_mode(config.host, config.wanted, config.maximum, dpi);
    if (!check_modes(&config, dpi, initial)) return 3;
    bool ok = true;
    for (unsigned i = 0; i < count; ++i)
    {
        struct size next = fit_mode(config.host, sizes[i], config.maximum, dpi);
        DEVMODEW mode = { .dmSize = sizeof(mode), .dmFields = DM_PELSWIDTH | DM_PELSHEIGHT,
                          .dmPelsWidth = next.width, .dmPelsHeight = next.height };
        if (ChangeDisplaySettingsW(&mode, CDS_TEST) || ChangeDisplaySettingsW(&mode, 0) ||
            !check_modes(&config, dpi, next))
        {
            fprintf(stderr, "Failed after selecting %ux%u\n", next.width, next.height);
            ok = false;
            break;
        }
    }
    if (ChangeDisplaySettingsW(NULL, 0) || !check_modes(&config, dpi, initial)) return 4;
    if (!ok) return 5;
    printf("display: switched through %u modes at %lu DPI and restored %ux%u\n",
           count, dpi, initial.width, initial.height);
    return 0;
}
