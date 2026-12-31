#define NP_DISPLAY_TEST
#include "../display.c"
#include <assert.h>

static void check_parser(void)
{
    struct size sizes[max_display_modes];
    unsigned count;
    assert(parse_sizes("3456x2234,3456x2160,2056x1329,960x600", sizes, &count));
    assert(count == 4 && sizes[0].width == 3456 && sizes[0].height == 2234);
    assert(sizes[1].height == 2160 && sizes[2].height == 1329 && sizes[3].width == 960);
    const char *invalid[] = {
        "", ",", "x", "1920x", "1920X1080", "01280x800", "1280x0800", "-1280x800",
        "1280x+800", "0x0", "65536x600", "640x999999999999", "99x100", "800x99",
        "1280x720,", "1280x720,,640x480", "640x480\n", "65535x65535x", "bad,640x480"
    };
    for (size_t i = 0; i < sizeof(invalid) / sizeof(*invalid); ++i)
        assert(!parse_sizes(invalid[i], sizes, &count));

    char full[8 * (max_display_modes + 1)] = "960x600";
    for (int i = 1; i < max_display_modes; ++i) strcat(full, ",960x600");
    assert(parse_sizes(full, sizes, &count) && count == max_display_modes);
    strcat(full, ",960x600");
    assert(!parse_sizes(full, sizes, &count));
}

static void check_nearest(unsigned host, unsigned requested, unsigned maximum, unsigned dpi, unsigned fitted)
{
    unsigned best = 0, distance = 9;
    for (unsigned size = requested - 8; size <= requested + 8 && size <= maximum; ++size)
    {
        unsigned delta = requested > size ? requested - size : size - requested;
        if (delta < distance && np_display_fits(host, size, dpi))
        {
            best = size;
            distance = delta;
        }
    }
    assert(fitted == best);
}

static void check_ratios(void)
{
    struct size panel = { 3456, 2234 }, desktop = { 2056, 1329 }, backing = { 4112, 2658 };
    struct size mode = fit_mode(desktop, panel, panel, 96);
    assert(mode.width == 3456 && mode.height == 2234);
    mode = fit_mode(desktop, desktop, panel, 96);
    assert(mode.width == 2056 && mode.height == 1329);
    mode = fit_mode(backing, (struct size){ 1920, 1080 }, panel, 192);
    assert(mode.width == 1920 && mode.height == 1080);

    // Reproduced on Wine 11.15 with the M1 Pro panel at 2056 x 1329.
    assert(!np_display_fits(2658, 2234, 96));
    assert(!np_display_fits(1329, 1117, 96));
    assert(np_display_fits(1329, 2234, 96));
    mode = fit_mode(backing, panel, panel, 96);
    assert(mode.width == 3456 && mode.height == 2232);
    mode = fit_mode(desktop, (struct size){ 1728, 1117 }, panel, 96);
    assert(mode.width == 1728 && mode.height == 1116);

    // On a Retina display 1935 is closer than 1932. Never round beyond the maximum.
    assert(np_display_fit(2658, 1934, 2234, 96) == 1935);
    assert(np_display_fit(2658, 1934, 1934, 96) == 1932);
    assert(np_display_fit(2658, 1934, 2234, 192) == 1935);
    assert(np_display_fit(2658, 1934, 2234, 0) == 0);
    assert(np_display_fit(2658, 1934, 1920, 96) == 0);
    assert(np_display_fit(2658, UINT32_MAX, UINT32_MAX, 96) == 0);
    assert(!np_display_fits(1920, 0, 96));
    assert(!np_display_fits(0, 1920, 96));
    assert(!np_display_fits(1920, 1920, 0));
    assert(!np_display_fits(UINT32_MAX, UINT32_MAX, UINT32_MAX));
    assert(np_display_fits(65535, 1, 1));
    assert(!np_display_fits(65536, 1, 1));
    assert(!np_display_fits(1, 65536, 1));

    // Exercise every pairing on the same display. Neither axis may overflow.
    const char *list = "3456x2234,3456x2160,2992x1934,2992x1870,2624x1696,2624x1640,"
                       "2560x1600,2336x1510,2336x1460,2056x1329,2056x1285,1920x1200,"
                       "1728x1117,1728x1080,1496x967,1496x935,1312x848,1312x820,"
                       "1280x800,1168x755,1168x730,960x600";
    struct size sizes[max_display_modes];
    unsigned count;
    assert(parse_sizes(list, sizes, &count) && count == 22);
    for (unsigned i = 0; i < count; ++i)
    for (unsigned j = 0; j < count; ++j)
    for (unsigned scale = 1; scale <= 2; ++scale)
    for (unsigned dpi = 96; dpi <= 192; dpi += 96)
    {
        struct size host = { sizes[i].width * scale, sizes[i].height * scale };
        struct size requested = sizes[j];
        mode = fit_mode(host, requested, panel, dpi);
        assert(mode.width <= panel.width && mode.height <= panel.height);
        check_nearest(host.width, requested.width, panel.width, dpi, mode.width);
        check_nearest(host.height, requested.height, panel.height, dpi, mode.height);
    }
}

int main(void)
{
    check_parser();
    check_ratios();
    puts("display: mode parsing, native maximum and Wine DPI ratio checks passed");
    return 0;
}
