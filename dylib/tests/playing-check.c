// np_playing_probe_layout against a hand-written prologue of the games-played report.

#include "../feats/playing.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int g_fails;

#define CHECK(cond, ...) do { if (!(cond)) { g_fails++; printf("FAIL: " __VA_ARGS__); printf("\n"); } } while (0)

static const uint32_t kReport[] = {
    0xD10603FF,   // sub    sp, sp, #0x180
    0xAA0003F3,   // mov    x19, x0
    0xB941B268,   // ldr    w8, [x19, #0x1b0]       not the count: 32-bit, not sign-extended
    0xB9A67268,   // ldrsw  x8, [x19, #0x2670]      count
    0x34000008,   // cbz    w8, ...
    0x5280BB09,   // mov    w9, #0x5d8              stride
    0xF953327A,   // ldr    x26, [x19, #0x2660]     array
    0xAA1A03F5,   // mov    x21, x26
    0xF8408EA8,   // ldr    x8, [x21, #8]!          CGameID
    0xB945D748,   // ldr    w8, [x26, #0x5d4]
    0x35000008,   // cbnz   w8, ...                 skip
    0xD65F03C0,   // ret
};

int main(void) {
    np_playing_layout_t l;
    CHECK(np_playing_probe_layout(kReport, sizeof(kReport) / 4, &l) == 0, "probe failed");
    CHECK(l.count_off == 0x2670, "count +0x%x", l.count_off);
    CHECK(l.array_off == 0x2660, "array +0x%x", l.array_off);
    CHECK(l.stride == 0x5d8, "stride 0x%x", l.stride);
    CHECK(l.game_off == 8, "game +0x%x", l.game_off);
    CHECK(l.skip_off == 0x5d4, "skip +0x%x", l.skip_off);

    // Without the skip test there is nothing to set, so the probe must refuse.
    uint32_t no_skip[sizeof(kReport) / 4];
    memcpy(no_skip, kReport, sizeof(no_skip));
    no_skip[10] = 0xD503201F;   // nop
    CHECK(np_playing_probe_layout(no_skip, sizeof(no_skip) / 4, &l) != 0, "probe without skip");

    // A count read from somewhere other than CUser.
    uint32_t other_base[sizeof(kReport) / 4];
    memcpy(other_base, kReport, sizeof(other_base));
    other_base[3] = 0xB9A67288;   // ldrsw x8, [x20, #0x2670]
    CHECK(np_playing_probe_layout(other_base, sizeof(other_base) / 4, &l) != 0, "probe off x20");

    CHECK(np_playing_app_of(1422450) == 1422450, "plain app");
    CHECK(np_playing_app_of(0x8000000002000000ULL | 730) == 0, "shortcut");

    // Launch options, as NotProton's launch hook sees them.
    const char *cmd = "NOTPROTON_WINE_STEAM=1 MANGOHUD=1 '/x/compatibilitytools.d/notproton-steamdriver/.'/run "
                      "waitforexitandrun  '/x/game.exe'";
    CHECK(np_playing_cmd_turns_on(cmd, "NOTPROTON_WINE_STEAM", "1"), "row on");
    CHECK(!np_playing_cmd_turns_on(cmd, "NOTPROTON_WINE", "1"), "a longer id is not this one");
    CHECK(!np_playing_cmd_turns_on("NOTPROTON_WINE_STEAM=0 run", "NOTPROTON_WINE_STEAM", "1"), "row off");
    CHECK(!np_playing_cmd_turns_on("XNOTPROTON_WINE_STEAM=1 run", "NOTPROTON_WINE_STEAM", "1"),
          "only a whole word");
    CHECK(!np_playing_cmd_turns_on("NOTPROTON_WINE_STEAM=10 run", "NOTPROTON_WINE_STEAM", "1"),
          "only the whole value");

    // A plugin folder with one declaring row: the launch that turns it on marks the app,
    // the next launch without it clears it again.
    char dir[] = "/tmp/playing-check.XXXXXX";
    if (mkdtemp(dir)) {
        char path[256];
        snprintf(path, sizeof(path), "%s/40-windows-steam.conf", dir);
        FILE *f = fopen(path, "w");
        if (f) {
            fputs("[NOTPROTON_WINE_STEAM]\nlabel = Windows Steam\nsteam_client = wine\n", f);
            fclose(f);
        }
        np_playing_note_launch(1422450, cmd, dir);
        CHECK(np_playing_declared(1422450), "declared after a launch with the row on");
        CHECK(!np_playing_declared(730), "other apps stay reported");
        np_playing_note_launch(1422450, "'/x/run' waitforexitandrun  '/x/game.exe'", dir);
        CHECK(!np_playing_declared(1422450), "cleared by a launch with the row off");

        // On another tool's page the row writes its env lines rather than its own name.
        f = fopen(path, "w");
        if (f) {
            fputs("[NOTPROTON_WINE_STEAM]\nlabel = Windows Steam\nenv = TOOL_STEAM=1\n"
                  "steam_client = wine\n", f);
            fclose(f);
        }
        np_playing_note_launch(1422450, "TOOL_STEAM=1 '/x/run' waitforexitandrun  '/x/game.exe'", dir);
        CHECK(np_playing_declared(1422450), "declared by the row's env lines");
        np_playing_note_launch(1422450, "TOOL_STEAM=0 '/x/run' waitforexitandrun  '/x/game.exe'", dir);
        CHECK(!np_playing_declared(1422450), "not by other values of them");
        unlink(path);
        rmdir(dir);
    }

    printf("playing-check: %s\n", g_fails ? "FAILED" : "ok");
    return g_fails != 0;
}
