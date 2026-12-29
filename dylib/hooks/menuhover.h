// Decides when steam_osx should take focus to move the menu bar, and when to give it back.
// Doesn't call macOS, so hovercheck can test it.
#ifndef NOTPROTON_HOOKS_MENUHOVER_H
#define NOTPROTON_HOOKS_MENUHOVER_H

#include <string.h>

#define NP_HOVER_TICK_MS      50
#define NP_HOVER_DWELL_MS     100   // rest on the edge this long to count as a hover
#define NP_HOVER_GIVEUP_MS    600   // stop waiting for focus
#define NP_HOVER_NOBAR_MS     1000  // we have focus but no bar showed up
#define NP_HOVER_SETTLE_MS    250   // let the bar finish hiding
#define NP_HOVER_AWAY_MAX_MS  2000  // the bar won't hide, give focus back anyway
#define NP_HOVER_STUCK_MS     300   // the bar should be hiding by now
#define NP_HOVER_RECENT_MS    1500  // look for a stuck bar this long after leaving it
#define NP_HOVER_TRIES        2
#define NP_HOVER_RAISE_MS     100   // enough time for Steam's window to come up
#define NP_HOVER_RAISE_MAX_MS 1000

typedef enum {
    NP_HOVER_IDLE,
    NP_HOVER_RAISE, // letting Steam's window come up first
    NP_HOVER_WAIT,  // asked for focus
    NP_HOVER_HOLD,  // got it
} np_hover_phase_t;

typedef enum { NP_HOVER_NONE, NP_HOVER_ACTIVATE, NP_HOVER_HANDBACK } np_hover_action_t;

typedef struct {
    int at_edge;      // pointer is on the top edge of a display
    int in_bar;       // pointer is where the menu bar goes
    int button_down;
    int active;       // steam_osx has focus
    int helper_front; // Steam Helper has focus
    int owns_bar;     // the menu bar is Steam's
    int bar_visible;
    int menu_open;
    int autohide;     // the macOS setting
    int bar_off;      // Big Picture turns the menu bar off
} np_hover_input_t;

typedef struct {
    np_hover_phase_t phase;
    int blocked; // don't try again until the pointer leaves the edge
    int asked;   // gave up waiting for focus, but it could still come
    int left;    // ms since the pointer left the bar
    int tries;   // attempts to free a stuck bar
    int dwell, waited, nobar, away, stuck;
} np_hover_t;

// The screenshot overlay is on the same level as the menu bar, so check the size too.
static inline int np_hover_is_bar(const char *owner, double width, double height) {
    return strcmp(owner, "Window Server") == 0 && width > 400 && height > 0 && height < 100;
}

static inline void np_hover_init(np_hover_t *h) {
    memset(h, 0, sizeof(*h));
    h->left = NP_HOVER_RECENT_MS;
}

static inline void np_hover_reset(np_hover_t *h, int blocked) {
    int left = h->left, tries = h->tries;
    np_hover_init(h);
    h->blocked = blocked;
    h->left = left;
    h->tries = tries;
}

// Most of the time the pointer position is enough.
static inline int np_hover_must_look(const np_hover_t *h, int in_bar) {
    return h->phase != NP_HOVER_IDLE || h->asked || in_bar || h->left < NP_HOVER_RECENT_MS;
}

static inline np_hover_action_t np_hover_ask(np_hover_t *h) {
    np_hover_reset(h, 0);
    h->phase = NP_HOVER_WAIT;
    return NP_HOVER_ACTIVATE;
}

// Steam was opened with the pointer already on the edge. Its window only comes up once the
// helper has focus, so wait for that before taking it.
static inline void np_hover_raise(np_hover_t *h) {
    np_hover_reset(h, 0);
    h->phase = NP_HOVER_RAISE;
}

static inline np_hover_action_t np_hover_step(np_hover_t *h, const np_hover_input_t *in) {
    const int dt = NP_HOVER_TICK_MS;

    if (in->in_bar)
        h->left = h->tries = 0;
    else if (h->left < NP_HOVER_RECENT_MS)
        h->left += dt;

    // The menu bar is Steam's, but Steam's window has focus.
    int can_ask = in->owns_bar && in->helper_front && !in->button_down && !in->bar_off;

    switch (h->phase) {
    case NP_HOVER_IDLE:
        if (h->asked && in->active) {
            h->phase = NP_HOVER_HOLD;
            return NP_HOVER_NONE;
        }
        if (in->at_edge) {
            h->stuck = 0;
            h->dwell = can_ask && !in->bar_visible && !h->blocked ? h->dwell + dt : 0;
            return h->dwell < NP_HOVER_DWELL_MS ? NP_HOVER_NONE : np_hover_ask(h);
        }
        h->blocked = h->dwell = 0;

        // The bar gets stuck if the helper takes focus while it's out.
        int stuck = can_ask && in->autohide && in->bar_visible && !in->in_bar && !in->menu_open
                    && h->left < NP_HOVER_RECENT_MS && h->tries < NP_HOVER_TRIES;
        h->stuck = stuck ? h->stuck + dt : 0;
        if (h->stuck < NP_HOVER_STUCK_MS)
            return NP_HOVER_NONE;
        h->tries++;
        return np_hover_ask(h);

    case NP_HOVER_RAISE:
        h->waited += dt;
        h->dwell = in->helper_front ? h->dwell + dt : 0;
        if (h->dwell >= NP_HOVER_RAISE_MS && can_ask && in->in_bar && in->autohide)
            return np_hover_ask(h);
        if (h->dwell >= NP_HOVER_RAISE_MS || h->waited >= NP_HOVER_RAISE_MAX_MS)
            np_hover_reset(h, 0);
        return NP_HOVER_NONE;

    case NP_HOVER_WAIT:
        if (in->active) {
            h->phase = NP_HOVER_HOLD;
            return NP_HOVER_NONE;
        }
        h->waited += dt;
        if (!in->helper_front || h->waited >= NP_HOVER_GIVEUP_MS) {
            np_hover_reset(h, 1);
            h->asked = 1;
        }
        return NP_HOVER_NONE;

    case NP_HOVER_HOLD:
        if (!in->active) {
            np_hover_reset(h, 1);
            // The bar may be stuck now, so watch it as if the pointer just left.
            if (in->helper_front && in->bar_visible)
                h->left = 0;
            return NP_HOVER_NONE;
        }
        if (in->menu_open) {
            h->away = h->nobar = 0;
            return NP_HOVER_NONE;
        }
        if (in->in_bar) {
            h->away = 0;
            h->nobar = in->bar_visible ? 0 : h->nobar + dt;
            if (h->nobar < NP_HOVER_NOBAR_MS)
                return NP_HOVER_NONE;
        } else {
            h->nobar = 0;
            h->away += dt;
            // Giving focus back while the bar is still moving would leave it stuck.
            if (h->away < (in->bar_visible ? NP_HOVER_AWAY_MAX_MS : NP_HOVER_SETTLE_MS))
                return NP_HOVER_NONE;
        }
        h->left = NP_HOVER_RECENT_MS;
        np_hover_reset(h, 1);
        return NP_HOVER_HANDBACK;
    }
    return NP_HOVER_NONE;
}

#endif // NOTPROTON_HOOKS_MENUHOVER_H
