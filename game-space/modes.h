#ifndef NP_DISPLAY_MODES_H
#define NP_DISPLAY_MODES_H

#include <CoreGraphics/CGDirectDisplay.h>
#include <IOKit/graphics/IOGraphicsTypes.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

enum { NP_DISPLAY_MODE_MAX = 256 };

typedef struct {
    uint32_t width, height;
    bool is_default;
} NPDisplayMode;

// Keep the largest modes first. Refresh rates and backing scales can share a size.
static inline size_t np_add_display_mode(NPDisplayMode *modes, size_t count, size_t capacity,
                                         size_t width, size_t height, bool is_default) {
    if (width < 100 || height < 100 || width > UINT16_MAX || height > UINT16_MAX) return count;
    size_t i = 0;
    for (; i < count; i++) {
        if (width == modes[i].width && height == modes[i].height) {
            modes[i].is_default |= is_default;
            return count;
        }
        if (width > modes[i].width || (width == modes[i].width && height > modes[i].height)) break;
    }
    if (i >= capacity) return count;
    if (count < capacity) count++;
    memmove(modes + i + 1, modes + i, (count - i - 1) * sizeof(*modes));
    modes[i] = (NPDisplayMode){ (uint32_t)width, (uint32_t)height, is_default };
    return count;
}

static inline size_t np_display_modes(CGDirectDisplayID display, NPDisplayMode *modes, size_t capacity) {
    if (!modes || !capacity) return 0;
    const void *key = kCGDisplayShowDuplicateLowResolutionModes, *value = kCFBooleanTrue;
    CFDictionaryRef options = CFDictionaryCreate(NULL, &key, &value, 1, NULL, NULL);
    CFArrayRef all = CGDisplayCopyAllDisplayModes(display, options);
    if (options) CFRelease(options);
    if (!all) return 0;

    size_t count = 0;
    for (CFIndex i = 0; i < CFArrayGetCount(all); i++) {
        CGDisplayModeRef mode = (CGDisplayModeRef)CFArrayGetValueAtIndex(all, i);
        uint32_t flags = CGDisplayModeGetIOFlags(mode);
        if ((flags & kDisplayModeNeverShowFlag) || !CGDisplayModeIsUsableForDesktopGUI(mode)) continue;
        // PixelWidth includes supersampled buffers larger than the panel.
        count = np_add_display_mode(modes, count, capacity, CGDisplayModeGetWidth(mode),
                                    CGDisplayModeGetHeight(mode), (flags & kDisplayModeDefaultFlag) != 0);
    }
    CFRelease(all);
    return count;
}

#endif
