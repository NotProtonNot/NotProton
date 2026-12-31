#include "modes.h"
#include <stdio.h>

// One probe serves both the shell and the Windows helper. Widths are desktop
// modes, not Retina backing-store widths (which can exceed the physical panel).
int np_print_resolution(const char *requested)
{
    NPDisplayMode modes[NP_DISPLAY_MODE_MAX];
    CGDirectDisplayID display = CGMainDisplayID();
    size_t count = np_display_modes(display, modes, NP_DISPLAY_MODE_MAX);
    if (!count) return 1;

    CGDisplayModeRef current = CGDisplayCopyDisplayMode(display);
    if (!current) return 1;
    NPDisplayMode selected = { CGDisplayModeGetWidth(current), CGDisplayModeGetHeight(current), false };
    CGDisplayModeRelease(current);
    if (!selected.width || !selected.height) return 1;
    if (requested && !strcmp(requested, "max")) selected = modes[0];
    else if (requested && *requested && strcmp(requested, "auto"))
    {
        size_t i;
        for (i = 0; i < count; ++i)
        {
            char size[32];
            snprintf(size, sizeof(size), "%ux%u", modes[i].width, modes[i].height);
            if (!strcmp(size, requested)) { selected = modes[i]; break; }
        }
        if (i == count)
            fprintf(stderr, "NotProton: unavailable full screen resolution, using the current desktop\n");
    }
    printf("%ux%u %ux%u ", selected.width, selected.height, modes[0].width, modes[0].height);
    for (size_t i = 0; i < count; ++i)
        printf("%s%ux%u", i ? "," : "", modes[i].width, modes[i].height);
    putchar('\n');
    return 0;
}
