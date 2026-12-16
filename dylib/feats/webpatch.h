// Enables Steam Play in the UI/enables the Compatibility tab in game properties
#ifndef NOTPROTON_FEATS_WEBPATCH_H
#define NOTPROTON_FEATS_WEBPATCH_H

#include <stddef.h>
#include <stdint.h>

int np_webpatch_should_patch(const char *path);

// Sets the default picker fallback for this thread. Names with characters outside
// letters, digits, '_', '$', '.' and '-' are dropped.
void np_webpatch_set_fallback_tool(const char *name);

#define NP_WEBPATCH_FEX_TOOLS_MAX 16

// Sets the tools this thread's CrossOver options panel treats as FEX. Names the
// fallback would drop are skipped, as is anything past NP_WEBPATCH_FEX_TOOLS_MAX.
void np_webpatch_set_fex_tools(const char *const *names, size_t count);
// Compat tool names, the CrossOver build each one runs and the architecture it runs it
// at, used to work out which runner variants can be offered for a game.
void np_webpatch_set_tool_builds(const char *const *names, const char *const *builds,
                                 const char *const *archs, size_t count);
void np_webpatch_set_tool_flavors(const char *const *names, const char *const *flavors,
                                  size_t count);

// NULL for a runner whose file couldn't be read, which hides the page.
void np_webpatch_set_defaults(const char *rosetta, const char *fex);

#define NP_WEBPATCH_BUILDS_MAX 32

typedef struct {
    const char *tool;     // Steam's name for the tool
    const char *build;
    const char *label;
    int         fex;
    const char *override; // KEY=VALUE lines, NULL when the build has no own set
    int         d3dmetal;
    int         crossarch;
} np_webpatch_build_t;

void np_webpatch_set_builds(const np_webpatch_build_t *builds, size_t count);

#define NP_DISABLE_MFXSWITCH_FILE "disable-mfxswitch"
#define NP_SHOW_ALL_PLUGINS_FILE "show-all-plugins"
#define NP_DISMISSED_FIXES_FILE "dismissed-fixes"
#define NP_DISMISSED_MARKS_FILE "dismissed-marks"
#define NP_DISMISSED_MAX        (256 * 1024)
#define NP_HIDE_FIX_ALERTS_FILE "hide-fix-alerts"
#define NP_HIDE_FIX_MARKS_FILE "hide-fix-marks"

// For tests, so they don't depend on the plugins or variants installed on the machine.
void np_webpatch_set_features(const char *ready, const char *rows);
void np_webpatch_set_show_all(int on);
void np_webpatch_set_fix_notices(int hidden);
void np_webpatch_set_variants(const char *rows);
char *np_webpatch_live_json(const char *const *names, const char *const *builds,
                            const char *const *archs, size_t count,
                            const char *const *mac_tools, size_t mac_count);

// The compat UIs, named so a caller can compare against the table rather than a literal
// of its own that a rename would leave behind. forcetool calls SpecifyCompatTool straight
// out; selecttool reads its list from the CompatManager routes.
#define NP_SHAPE_FORCETOOL  "forcetool"
#define NP_SHAPE_SELECTTOOL "selecttool"

int np_webpatch_has_shape(const uint8_t *src, size_t src_len);

// `out_shape` is optional and names the compat UI the chunk carried, so a caller can tell
// which page it just served without probing the bytes a second time. It is set whenever a
// shape is identified, including the drifted case that returns NULL.
char *np_webpatch_transform(const uint8_t *src, size_t src_len, size_t *out_len,
                            const char **out_shape);

#endif // NOTPROTON_FEATS_WEBPATCH_H
