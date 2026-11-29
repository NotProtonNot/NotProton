// Games a Windows Steam reports as played
#ifndef NOTPROTON_FEATS_PLAYING_H
#define NOTPROTON_FEATS_PLAYING_H

#include <stdint.h>
#include <stddef.h>

// Where CUser keeps its running games, read out of the function that reports them.
typedef struct {
    uint32_t array_off;   // CUser: pointer to the running-game entries
    uint32_t count_off;   // CUser: how many there are
    uint32_t stride;      // size of one entry
    uint32_t game_off;    // entry: its CGameID
    uint32_t skip_off;    // entry: nonzero leaves it out of the report
} np_playing_layout_t;

// 0 on success. insns is the start of the report function.
int np_playing_probe_layout(const uint32_t *insns, size_t count, np_playing_layout_t *out);

// The app id of a CGameID, or 0 for a mod or shortcut.
uint32_t np_playing_app_of(uint64_t game_id);

// A launch: whether its command turns on a plugin row that says "steam_client = wine"
// (its launch option NAME=<on value>, or for another tool all of its env lines).
// plugins_dir holds the plugin *.conf files.
void np_playing_note_launch(uint32_t appid, const char *cmd, const char *plugins_dir);

// True when the app's last launch turned such a row on.
int np_playing_declared(uint32_t appid);

// The row a command turns on, or 0. Exposed for the tests.
int np_playing_cmd_turns_on(const char *cmd, const char *id, const char *on);

#endif // NOTPROTON_FEATS_PLAYING_H
