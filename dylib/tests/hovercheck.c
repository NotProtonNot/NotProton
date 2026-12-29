// Runs the menu bar logic against a tiny fake macOS. It follows what the real one did in logs:
// the bar only starts moving while steam_osx has focus, always finishes a move it started, and
// focus takes a moment to change.
#include <stdio.h>
#include "../hooks/menuhover.h"

enum { HELPER, STEAM, OTHER };

typedef struct {
    int front, owner, edge, bar_area, button, menu;
    int bar;              // is it out
    int slide, slide_to;  // ms left until it's done moving, and where to
    int hold;             // ms the pointer has been waiting for it to move
    int grant, grant_in;  // does asking for focus work, and ms until we get it
    int grant_delay;
    int autohide_off, handoff_in;
    int big_picture;      // the bar can't show at all
    int activations, handbacks;
    np_hover_t h;
} world_t;

static int failures;

static void check(int ok, const char *what) {
    if (!ok) {
        printf("FAIL %s\n", what);
        failures++;
    }
}

static world_t world(void) {
    world_t w = { .front = HELPER, .owner = STEAM, .grant = 1, .grant_in = -1, .handoff_in = -1,
                  .grant_delay = NP_HOVER_TICK_MS };
    np_hover_init(&w.h);
    return w;
}

static void run(world_t *w, int ms) {
    for (int t = 0; t < ms; t += NP_HOVER_TICK_MS) {
        if (w->grant_in >= 0 && (w->grant_in -= NP_HOVER_TICK_MS) < 0) {
            w->front = STEAM;
            w->owner = STEAM;
        }
        if (w->handoff_in >= 0 && (w->handoff_in -= NP_HOVER_TICK_MS) < 0)
            w->front = HELPER;
        int owner_active = w->front == w->owner;
        if (w->big_picture) {
            w->bar = w->slide = 0;
        } else if (w->autohide_off) {
            w->bar = 1;
        } else if (w->slide) {
            w->slide -= NP_HOVER_TICK_MS;
            w->bar = w->slide ? 1 : w->slide_to;
        } else if (owner_active) {
            int want = w->bar ? (w->bar_area || w->menu) : w->edge;
            w->hold = want != w->bar ? w->hold + NP_HOVER_TICK_MS : 0;
            if (w->hold >= 100) {
                w->hold = 0;
                w->slide = 150;
                w->slide_to = want;
                w->bar = 1;
            }
        }
        np_hover_input_t in = {
            .at_edge = w->edge, .in_bar = w->bar_area, .button_down = w->button,
            .active = w->front == STEAM, .helper_front = w->front == HELPER,
            .owns_bar = w->owner == STEAM, .bar_visible = w->bar, .menu_open = w->menu,
            .autohide = !w->autohide_off,
            .bar_off = w->big_picture && w->front == HELPER,
        };
        switch (np_hover_step(&w->h, &in)) {
        case NP_HOVER_ACTIVATE:
            w->activations++;
            if (w->grant) w->grant_in = w->grant_delay;
            break;
        case NP_HOVER_HANDBACK:
            w->handbacks++;
            w->front = HELPER;
            break;
        case NP_HOVER_NONE:
            break;
        }
    }
}

static void pointer(world_t *w, int edge, int bar_area) {
    w->edge = edge;
    w->bar_area = bar_area;
}

static int settled(const world_t *w) {
    return w->front == HELPER && !w->bar && w->h.phase == NP_HOVER_IDLE;
}

int main(void) {
    world_t w = world();
    for (int i = 0; i < 5; i++) {
        pointer(&w, 1, 1);
        run(&w, 600);
        check(w.bar && w.front == STEAM, "hovering over Steam's window shows the bar");
        pointer(&w, 0, 1);
        run(&w, 3000);
        check(w.bar, "the bar stays while the pointer is on it");
        pointer(&w, 0, 0);
        run(&w, 1000);
        check(settled(&w), "leaving hides the bar and gives focus back");
    }
    check(w.activations == 5 && w.handbacks == 5, "each hover borrows focus once");

    w = world();
    pointer(&w, 1, 1);
    run(&w, 50);
    pointer(&w, 0, 0);
    run(&w, 500);
    check(w.activations == 0, "brushing the edge does nothing");

    w = world();
    w.button = 1;
    pointer(&w, 1, 1);
    run(&w, 1000);
    check(w.activations == 0, "dragging a window to the edge does nothing");

    // The pointer reaches the edge just as Steam hands focus to the helper, at every timing.
    for (int ms = 0; ms <= 600; ms += NP_HOVER_TICK_MS) {
        w = world();
        w.front = STEAM;
        w.handoff_in = ms;
        pointer(&w, 1, 1);
        run(&w, 1500);
        check(w.bar, "the bar shows however the pointer and the handoff overlap");
        pointer(&w, 0, 0);
        run(&w, 2500);
        check(settled(&w), "and it hides again");
        int before = w.activations;
        run(&w, 20000);
        check(w.activations == before, "and focus is left alone after that");
    }

    check(np_hover_is_bar("Window Server", 1800, 39), "the real menu bar counts as the bar");
    check(!np_hover_is_bar("Screenshot", 1800, 1169), "the screenshot overlay doesn't");
    check(!np_hover_is_bar("Window Server", 1800, 1169), "nor does anything full height");

    // Cmd+Tab with the pointer already on the edge. This used to leave the bar stuck out.
    for (int ms = 0; ms <= 600; ms += NP_HOVER_TICK_MS) {
        for (int stay = 0; stay <= 3000; stay += 250) {
            w = world();
            w.front = STEAM;
            w.handoff_in = ms;
            pointer(&w, 1, 1);
            np_hover_raise(&w.h);
            run(&w, ms + NP_HOVER_TICK_MS);
            check(w.front == HELPER, "Steam's window comes up while the pointer is still on the bar");
            run(&w, stay);
            check(stay < 1000 || (w.bar && w.front == STEAM), "then the bar shows and can hide normally");
            pointer(&w, 0, 0);
            run(&w, 2500);
            check(settled(&w) && w.activations <= 2, "and it hides once the pointer leaves");
        }
    }

    w = world();
    w.front = STEAM;
    np_hover_raise(&w.h);
    run(&w, 2000);
    check(w.h.phase == NP_HOVER_IDLE && w.activations == 0, "a handoff that never comes is given up on");

    w = world();
    pointer(&w, 1, 1);
    run(&w, 600);
    pointer(&w, 0, 0);
    w.menu = 1;
    run(&w, 6000);
    check(w.front == STEAM && w.bar, "an open menu keeps focus however long it is open");
    w.menu = 0;
    w.front = HELPER;
    run(&w, 1500);
    check(settled(&w) && w.activations == 2, "a menu item that opens a Steam window can't freeze the bar");

    for (int stay = 200; stay <= 3000; stay += 200) {
        w = world();
        w.grant_delay = NP_HOVER_GIVEUP_MS + 400;
        pointer(&w, 1, 1);
        run(&w, stay);
        pointer(&w, 0, 0);
        run(&w, 5000);
        check(settled(&w) && w.activations == 1, "focus that comes late is still given back");
    }

    w = world();
    w.grant = 0;
    pointer(&w, 1, 1);
    run(&w, 10000);
    check(w.activations == 1, "if macOS says no, don't ask again until the pointer leaves");

    w = world();
    pointer(&w, 1, 1);
    run(&w, 600);
    w.front = w.owner = OTHER;
    run(&w, 3000);
    check(w.front == OTHER && w.activations == 1 && w.handbacks == 0, "switching apps mid-hover is left alone");

    w = world();
    w.autohide_off = 1;
    w.bar = 1;
    pointer(&w, 1, 1);
    run(&w, 5000);
    check(w.activations == 0, "nothing happens with auto-hide off");
    w.front = STEAM;
    w.h.phase = NP_HOVER_HOLD;
    pointer(&w, 0, 0);
    run(&w, 2500);
    check(w.front == HELPER, "with auto-hide off, focus still comes back");
    int before = w.activations;
    for (int i = 0; i < 5; i++) {
        pointer(&w, i & 1, 1);
        run(&w, 500);
        pointer(&w, 0, 0);
        run(&w, 2500);
    }
    check(w.activations == before, "with auto-hide off, crossing the bar does nothing");

    for (int off = 0; off <= 1; off++) {
        w = world();
        w.big_picture = 1;
        w.autohide_off = off;
        for (int i = 0; i < 3; i++) {
            pointer(&w, 1, 1);
            run(&w, 2000);
            pointer(&w, 0, 0);
            run(&w, 2000);
        }
        check(w.activations == 0 && w.front == HELPER, "hovering in Big Picture does nothing");
    }

    w = world();
    w.big_picture = 1;
    w.front = STEAM;
    w.handoff_in = 200;
    pointer(&w, 1, 1);
    np_hover_raise(&w.h);
    run(&w, 3000);
    check(w.activations == 0 && w.front == HELPER, "nor does switching to Big Picture with the pointer on the edge");

    if (failures) {
        printf("==> hovercheck: %d check(s) failed\n", failures);
        return 1;
    }
    printf("==> hovercheck: the menu bar shows and hides over Steam's window and focus always returns\n");
    return 0;
}
