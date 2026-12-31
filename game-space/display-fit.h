#ifndef NP_DISPLAY_FIT_H
#define NP_DISPLAY_FIT_H

#include <stdbool.h>
#include <stdint.h>

// Wine's monitor_get_dpi reduces dpi * host / game to a pair of 16-bit integers.
// Some scaled desktops otherwise abort in make_ratio before a window can open.
static inline bool np_display_fits(unsigned host, unsigned game, unsigned dpi)
{
    uint64_t numerator = (uint64_t)host * dpi, a = numerator, b = game;
    if (!host || !game || !dpi || numerator > UINT32_MAX) return false;
    while (b)
    {
        uint64_t next = a % b;
        a = b;
        b = next;
    }
    return numerator / a <= UINT16_MAX && game / a <= UINT16_MAX;
}

// Find the nearest representable dimension without exceeding the panel.
// Prefer rounding down on ties. Zero means no close match.
static inline unsigned np_display_fit(unsigned host, unsigned requested, unsigned maximum, unsigned dpi)
{
    if (!requested || requested > maximum || maximum > UINT16_MAX) return 0;
    for (unsigned delta = 0; delta <= 8 && delta < requested; ++delta)
    {
        if (np_display_fits(host, requested - delta, dpi)) return requested - delta;
        if (delta && requested + delta <= maximum && np_display_fits(host, requested + delta, dpi))
            return requested + delta;
    }
    return 0;
}

#endif
