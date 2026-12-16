// Compatibility tool support
#include "compat.h"
#include "conf.h"
#include "prefixstate.h"
#include "../util/log.h"
#include "../util/file.h"
#include "../util/a64.h"
#include "../util/ptr.h"
#include "../resolver/anchor.h"
#include "../core/island.h"
#include "../core/macho.h"

#include <dirent.h>
#include <errno.h>
#include <limits.h>
#include <mach/mach.h>
#include <dlfcn.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

// The client maps Cloud's Windows path roots into the compat prefix only when
// the tool's name contains "proton" so without a match every AutoCloud rule silently
// skips the app.
#define TOOL_DIR_NAME "notproton"
#define TOOL_RUN      "/run"

#define COMPAT_MANAGER_ENABLED_OFF  0x7B0
#define COMPAT_MANAGER_USER_OFF     0x300  // CUser *
#define COMPAT_TOOL_STRIDE          0x130
#define COMPAT_TOOL_FLAGS_OFF       0x28  // bit 0: tool needs no downloaded app
#define COMPAT_TOOL_FLAG_NO_APP     0x1
#define COMPAT_TOOL_FROM_OSLIST_OFF 0x70
#define COMPAT_TOOL_TO_OSLIST_OFF   0x78

#define COMPAT_MAPPING_PRIORITY_GLOBAL 75
#define COMPAT_MAPPING_PRIORITY_APP    250

static const char TOOL_MANIFEST[] =
    "\"manifest\"\n"
    "{\n"
    "  \"version\" \"2\"\n"
    "  \"commandline\" \"" TOOL_RUN " %verb%\"\n"
    "}\n";

// Steam's compatibilitytools.d scanner registers a tool when this file is present
// in the tool subdirectory. install_path is "." because the manifest lives inside
// the tool directory. to_oslist is macos
static const char TOOL_DECLARATION_FMT[] =
    "\"compatibilitytools\"\n"
    "{\n"
    "  \"compat_tools\"\n"
    "  {\n"
    "    \"%s\"\n"
    "    {\n"
    "      \"install_path\" \".\"\n"
    "      \"display_name\" \"%s\"\n"
    "      \"from_oslist\" \"windows\"\n"
    "      \"to_oslist\" \"macos\"\n"
    "    }\n"
    "  }\n"
    "}\n";

#include "compat_run.h"  // RUN_SCRIPT, generated from compat_run.sh
#include "native_run.h"  // NATIVE_RUN_SCRIPT, generated from native_run.sh

// Steam offers it for games with a Mac build. Not notproton*, so it gets no runner or prefix rows.
#define NATIVE_TOOL_NAME    "np-native"
#define NATIVE_TOOL_DISPLAY "Native (with plugins)"

static const char NATIVE_TOOL_DECLARATION[] =
    "\"compatibilitytools\"\n"
    "{\n"
    "  \"compat_tools\"\n"
    "  {\n"
    "    \"" NATIVE_TOOL_NAME "\"\n"
    "    {\n"
    "      \"install_path\" \".\"\n"
    "      \"display_name\" \"" NATIVE_TOOL_DISPLAY "\"\n"
    "      \"from_oslist\" \"macos\"\n"
    "      \"to_oslist\" \"macos\"\n"
    "    }\n"
    "  }\n"
    "}\n";

static int write_file(const char *path, const char *content, int executable) {
    FILE *f = fopen(path, "w");
    if (!f) return -1;
    fputs(content, f);
    int err = fclose(f);
    if (executable)
        chmod(path, 0755);
    return err ? -1 : 0;
}

static int ensure_dir(const char *path) {
    struct stat st;
    if (stat(path, &st) == 0)
        return S_ISDIR(st.st_mode) ? 0 : -1;
    return mkdir(path, 0755);
}

static int32_t g_tool_shift;
static int32_t g_head_shift;

// LDR Wt,[X0,#imm]. Writes the byte offset and destination register.
static int ldr32_from_x0(uint32_t w, uint32_t *off, uint32_t *rt) {
    if ((w & 0xFFC003E0u) != 0xB9400000u) return 0;
    *rt  = w & 0x1Fu;
    *off = ((w >> 10) & 0xFFFu) * 4u;
    return 1;
}

// LDR Xt,[Xn,#imm] for a named base register.
static int ldr64_from(uint32_t w, uint32_t base, uint32_t *off) {
    if ((w & 0xFFC00000u) != 0xF9400000u) return 0;
    if (((w >> 5) & 0x1Fu) != base) return 0;
    *off = ((w >> 10) & 0xFFFu) * 8u;
    return 1;
}

static int ldr64_from_x0(uint32_t w, uint32_t *off) {
    return ldr64_from(w, 0, off);
}

// LDRB Wt,[Xn,#imm] for a named base register.
static int ldrb_from(uint32_t w, uint32_t base, uint32_t *off) {
    if ((w & 0xFFC00000u) != 0x39400000u) return 0;
    if (((w >> 5) & 0x1Fu) != base) return 0;
    *off = (w >> 10) & 0xFFFu;
    return 1;
}

// MOV Xd,X0, which assembles as ORR Xd,XZR,X0. Writes the destination register.
static int mov_from_x0(uint32_t w, uint32_t *rd) {
    if ((w & 0xFFFFFFE0u) != 0xAA0003E0u) return 0;
    *rd = w & 0x1Fu;
    return 1;
}

// CBZ Wt. Writes the branch target.
static int cbz32(uintptr_t pc, uint32_t w, uint32_t rt, uintptr_t *target) {
    if ((w & 0xFF000000u) != 0x34000000u) return 0;
    if ((w & 0x1Fu) != rt) return 0;
    int32_t imm = (int32_t)((w >> 5) & 0x7FFFFu);
    imm = (imm << 13) >> 13;
    *target = pc + (uintptr_t)(imm * 4);
    return 1;
}

// The oslist gate compares both oslist strings, so its two loads sit at the far
// end of the struct and corroborate a shift derived at the near end. The base
// register is whatever the compiler picked, so a build that stops using the one
// seen here yields nothing and the shift stands on the near-end pair alone.
// Returns the number of offsets written.
static int probe_oslist_offsets(uintptr_t oslist_gate, uint32_t base,
                                uint32_t *from_off, uint32_t *to_off) {
    if (!oslist_gate) return 0;

    uint32_t seen[2];
    int n = 0;
    for (uintptr_t pc = oslist_gate - 0x40; pc <= oslist_gate + 0x20; pc += 4) {
        uint32_t off;
        if (!ldr64_from(*(const uint32_t *)pc, base, &off)) continue;
        if (n > 0 && seen[0] == off) continue;
        if (n > 1 && seen[1] == off) continue;
        if (n == 2) return 0;
        seen[n++] = off;
    }
    if (n != 2) return 0;

    // to_oslist sits above from_oslist in the struct, whichever order the
    // comparison happens to load them in.
    *to_off   = seen[0] > seen[1] ? seen[0] : seen[1];
    *from_off = seen[0] > seen[1] ? seen[1] : seen[0];
    return 2;
}

int np_compat_probe_tool_layout(uintptr_t appid_gate, uintptr_t oslist_gate) {
    if (!appid_gate) return 0;

    uint32_t appid_off, rt;
    if (!ldr32_from_x0(*(const uint32_t *)appid_gate, &appid_off, &rt)) {
        NP_WARN("np_compat_probe_tool_layout: 0x%lx is not the appid load",
                (unsigned long)appid_gate);
        return 0;
    }

    uintptr_t local_path;
    if (!cbz32(appid_gate + 4, *(const uint32_t *)(appid_gate + 4), rt, &local_path)) {
        NP_WARN("np_compat_probe_tool_layout: no appid branch after 0x%lx",
                (unsigned long)appid_gate);
        return 0;
    }

    // The install field is the first thing the local path wants, within a few
    // instructions of the branch landing.
    uint32_t install_off = 0;
    for (uintptr_t pc = local_path; pc < local_path + 0x20; pc += 4) {
        if (ldr64_from_x0(*(const uint32_t *)pc, &install_off)) break;
    }
    if (!install_off) {
        NP_WARN("np_compat_probe_tool_layout: no install load at 0x%lx",
                (unsigned long)local_path);
        return 0;
    }

    int32_t by_appid   = (int32_t)appid_off   - COMPAT_TOOL_APPID_OFF;
    int32_t by_install = (int32_t)install_off - COMPAT_TOOL_INSTALL_OFF;
    if (by_appid < 0) {
        NP_ERR("np_compat_probe_tool_layout: the tool fields moved %+d, which no inserted "
               "field explains", by_appid);
        return 0;
    }
    if (by_appid != by_install) {
        NP_ERR("np_compat_probe_tool_layout: appid moved %+d but install moved %+d; "
               "the tool layout no longer shifts as one block",
               by_appid, by_install);
        return 0;
    }

    // COMPAT_TOOL_TO_OSLIST_OFF is the highest field written into a registration,
    // so agreement there means the shift holds across every field in use rather
    // than only the two it was read from.
    uint32_t from_off = 0, to_off = 0;
    if (probe_oslist_offsets(oslist_gate, 21, &from_off, &to_off) == 2) {
        int32_t by_from = (int32_t)from_off - COMPAT_TOOL_FROM_OSLIST_OFF;
        int32_t by_to   = (int32_t)to_off   - COMPAT_TOOL_TO_OSLIST_OFF;
        if (by_from != by_appid || by_to != by_appid) {
            NP_ERR("np_compat_probe_tool_layout: near fields moved %+d but oslist "
                   "moved %+d/%+d; the tool layout no longer shifts as one block",
                   by_appid, by_from, by_to);
            return 0;
        }
        NP_DBG("np_compat_probe_tool_layout: oslist offsets 0x%x/0x%x agree on %+d",
               from_off, to_off, by_appid);
    }

    g_tool_shift = by_appid;
    if (g_tool_shift)
        NP_LOG("np_compat_probe_tool_layout: tool fields from install onward are "
               "%+d from the baseline (appid 0x%x, install 0x%x)",
               g_tool_shift, appid_off, install_off);
    return 1;
}

// The manager is a much larger object than a tool entry and grows in the middle,
// so a single distance does not describe it the way one does for the tool tail:
// the tool array and its count sit below the growth and do not move, while the
// enabled flag sits above it and does. Reading the flag's own offset back keeps
// the two independent.
static uint32_t g_enabled_off = COMPAT_MANAGER_ENABLED_OFF;

int np_compat_probe_enabled_off(uintptr_t bis_enabled) {
    if (!bis_enabled) return 0;

    // this arrives in X0 and is parked in a callee-saved register before the
    // profiling call clobbers it, so the flag is read through that register.
    uint32_t base = 0;
    int have_base = 0;
    for (uintptr_t pc = bis_enabled; pc < bis_enabled + 0x40; pc += 4) {
        if (mov_from_x0(*(const uint32_t *)pc, &base)) { have_base = 1; break; }
    }
    if (!have_base) {
        NP_WARN("np_compat_probe_enabled_off: this is never parked in a register "
                "at 0x%lx", (unsigned long)bis_enabled);
        return 0;
    }

    // The flag is the first thing the body tests, ahead of any other byte read
    // through that register.
    uint32_t off = 0;
    int found = 0;
    for (uintptr_t pc = bis_enabled; pc < bis_enabled + 0x80; pc += 4) {
        if (ldrb_from(*(const uint32_t *)pc, base, &off)) { found = 1; break; }
    }
    if (!found) {
        NP_WARN("np_compat_probe_enabled_off: no flag load through x%u at 0x%lx",
                base, (unsigned long)bis_enabled);
        return 0;
    }

    // A tiny offset would mean the match landed on some unrelated early byte
    // read rather than on the flag, which sits far into the object.
    if (off < 0x100) {
        NP_ERR("np_compat_probe_enabled_off: 0x%x is too low to be the enabled "
               "flag; refusing to write it", off);
        return 0;
    }

    if (off != g_enabled_off)
        NP_LOG("np_compat_probe_enabled_off: enabled flag at 0x%x, %+d from the "
               "baseline", off, (int32_t)off - COMPAT_MANAGER_ENABLED_OFF);
    g_enabled_off = off;
    return 1;
}

uint32_t np_compat_enabled_off(void) {
    return g_enabled_off;
}

static uint32_t g_windows_only_off;

int np_compat_probe_windows_only_off(uintptr_t get_wildcard_mapping, uintptr_t lookup) {
    if (!get_wildcard_mapping || !lookup) return 0;

    // The offset only exists in the code. Right before calling the lookup,
    // GetWildcardMapping puts manager + offset in x0. An x0 built from SP is a
    // local variable.
    for (uintptr_t pc = get_wildcard_mapping; pc < get_wildcard_mapping + 0x100; pc += 4) {
        uintptr_t target;
        if (!a64_bl(pc, *(const uint32_t *)pc, &target) || target != lookup) continue;

        for (int back = 1; back <= 4 && pc - 4u * back >= get_wildcard_mapping; back++) {
            uint32_t rd, rn, imm;
            if (a64_add_imm(*(const uint32_t *)(pc - 4u * back), &rd, &rn, &imm) &&
                rd == 0 && rn != A64_SP) {
                g_windows_only_off = imm;
                NP_LOG("np_compat_probe_windows_only_off: windows-only table at 0x%x", imm);
                return 1;
            }
        }
        break;
    }
    NP_WARN("np_compat_probe_windows_only_off: no table argument for 0x%lx in 0x%lx",
            (unsigned long)lookup, (unsigned long)get_wildcard_mapping);
    return 0;
}

bool np_compat_is_windows_only_table(const void *compat_mgr, const void *map) {
    return compat_mgr && g_windows_only_off &&
           map == (const uint8_t *)compat_mgr + g_windows_only_off;
}

void *np_compat_user(const void *compat_mgr) {
    if (!compat_mgr) return NULL;
    uint64_t user = *(const uint64_t *)((const uint8_t *)compat_mgr + COMPAT_MANAGER_USER_OFF);
    return np_plausible_ptr(user) ? (void *)(uintptr_t)user : NULL;
}

uint32_t np_compat_tool_off(uint32_t reference_off) {
    if (reference_off < COMPAT_TOOL_HEAD_OFF) return reference_off;
    if (reference_off < COMPAT_TOOL_INSTALL_OFF)
        return (uint32_t)((int32_t)reference_off + g_head_shift);
    return (uint32_t)((int32_t)reference_off + g_tool_shift);
}

// LDR Xt,[Xn,#imm] or LDR Xt,[Xn,#imm]!. Writes the base register and the offset.
static int ldr64_any(uint32_t w, uint32_t *base, int32_t *off) {
    if ((w & 0xFFC00000u) == 0xF9400000u) {
        *base = (w >> 5) & 0x1Fu;
        *off = (int32_t)(((w >> 10) & 0xFFFu) * 8u);
        return 1;
    }
    if ((w & 0xFFE00C00u) == 0xF8400C00u) {
        int32_t imm = (int32_t)((w >> 12) & 0x1FFu);
        *base = (w >> 5) & 0x1Fu;
        *off = imm & 0x100 ? imm - 0x200 : imm;
        return 1;
    }
    return 0;
}

int np_compat_probe_head_shift(uintptr_t yld_register_tool) {
    if (!yld_register_tool) return 0;

    const uint32_t *code = (const uint32_t *)yld_register_tool;
    uint32_t holds = 1u << 1;
    for (int i = 0; i < 64; i++) {
        uint32_t w = code[i], base;
        int32_t off;
        if ((w & 0xFFE0FFE0u) == 0xAA0003E0u) {
            uint32_t rd = w & 0x1Fu, rm = (w >> 16) & 0x1Fu;
            holds = (holds & ~(1u << rd)) | ((holds >> rm & 1u) << rd);
            continue;
        }
        if ((w & 0xFC000000u) == 0x94000000u || (w & 0xFFFFFC1Fu) == 0xD63F0000u) {
            holds &= ~0x7FFFFu;
            continue;
        }
        if ((w & 0x7F800000u) == 0x52800000u || (w & 0x7F800000u) == 0x12800000u) {
            holds &= ~(1u << (w & 0x1Fu));
            continue;
        }
        if (!ldr64_any(w, &base, &off) || !(holds >> base & 1u)) continue;

        int32_t shift = off - COMPAT_TOOL_NAME_OFF;
        if (shift < 0 || shift % 8 || shift > g_tool_shift) {
            NP_ERR("np_compat_probe_head_shift: the name loads from +0x%x, which leaves the "
                   "head %+d against a tail of %+d", (unsigned)off, shift, g_tool_shift);
            return 0;
        }
        g_head_shift = shift;
        if (shift)
            NP_LOG("np_compat_probe_head_shift: tool fields from +0x%x to install are %+d "
                   "from the baseline (name 0x%x)", COMPAT_TOOL_HEAD_OFF, shift, (unsigned)off);
        return 1;
    }
    NP_WARN("np_compat_probe_head_shift: no name load from the tool in 0x%lx",
            (unsigned long)yld_register_tool);
    return 0;
}

size_t np_compat_tool_stride(void) {
    return (size_t)((int32_t)COMPAT_TOOL_STRIDE + g_tool_shift);
}

// The compatibility tool needs to go in the folder Steam normally (on Linux)
// scans for compatibility tools. So the tool is shoved into
// ~/Library/Application Support/Steam/compatibilitytools.d and
// STEAM_EXTRA_COMPAT_TOOLS_PATHS points there.
void np_compat_export_tools_path(void) {
    const char *home = np_home_dir();
    if (!home) return;
    if (getenv("STEAM_EXTRA_COMPAT_TOOLS_PATHS")) return;

    char tools_dir[512];
    snprintf(tools_dir, sizeof(tools_dir),
             "%s/Library/Application Support/Steam/compatibilitytools.d", home);

    setenv("STEAM_EXTRA_COMPAT_TOOLS_PATHS", tools_dir, 1);
    NP_LOG("np_compat_export_tools_path: set STEAM_EXTRA_COMPAT_TOOLS_PATHS=%s",
           tools_dir);
}

typedef struct {
    char name[64];
    char build[NP_BUILD_ID_MAX + 1];
    char flavor[16];
    char display[96];
    char dir[640];
} tool_entry_t;

// Steam keeps pointers into g_tools.
static tool_entry_t *g_tools;
static int g_tool_count;
static int g_tool_cap;
static int g_tool_list_present;

// Ports share the native launcher, but never participate in the CrossOver fallback.
#define PORT_PREFIX "np-port-"
static tool_entry_t *g_ports;
static int g_port_count;

#define ADOPTED_MAX 32

static tool_entry_t g_adopted[ADOPTED_MAX];
static int g_adopted_count;

static int is_name_char(char c, const char *extra) {
    if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))
        return 1;
    return c && strchr(extra, c);
}

static int is_token(const char *s, const char *extra) {
    if (!*s) return 0;
    for (; *s; s++)
        if (!is_name_char(*s, extra)) return 0;
    return 1;
}

static int is_tool_name(const char *s) {
    return s && strncmp(s, TOOL_DIR_NAME, strlen(TOOL_DIR_NAME)) == 0 && is_token(s, "._-");
}

static int is_display(const char *s) {
    if (!*s) return 0;
    for (; *s; s++)
        if (*s == '"' || *s == '\\' || (unsigned char)*s < 0x20) return 0;
    return 1;
}

static int parse_tool_line(char *line, tool_entry_t *out) {
    char *field[4];
    int n = 0;
    char *save = NULL;
    for (char *tok = strtok_r(line, "\t", &save); tok && n < 4;
         tok = strtok_r(NULL, "\t", &save))
        field[n++] = tok;
    if (n != 4) return 0;

    if (!is_tool_name(field[0]) || !np_is_build_id(field[1])
        || (strcmp(field[2], "fex") != 0 && strcmp(field[2], "rosetta") != 0)
        || !is_display(field[3]))
        return 0;
    if (strlen(field[0]) >= sizeof(out->name) || strlen(field[1]) >= sizeof(out->build)
        || strlen(field[3]) >= sizeof(out->display))
        return 0;

    snprintf(out->name, sizeof(out->name), "%s", field[0]);
    snprintf(out->build, sizeof(out->build), "%s", field[1]);
    snprintf(out->flavor, sizeof(out->flavor), "%s", field[2]);
    snprintf(out->display, sizeof(out->display), "%s", field[3]);
    return 1;
}

int np_compat_load_tool_list(const char *path, const char *tools_dir) {
    g_tool_count = 0;
    g_tool_list_present = 0;
    g_adopted_count = 0;

    FILE *f = fopen(path, "r");
    if (!f) {
        NP_WARN("np_compat_load_tool_list: %s is missing, so no build has a tool "
                "until NotProton sets one up", path);
        return 0;
    }
    g_tool_list_present = 1;

    char line[512];
    int lineno = 0;
    while (fgets(line, sizeof(line), f)) {
        lineno++;
        line[strcspn(line, "\r\n")] = '\0';
        if (!line[0]) continue;

        tool_entry_t entry;
        if (!parse_tool_line(line, &entry)) {
            NP_WARN("np_compat_load_tool_list: %s line %d is not a tool, skipped",
                    path, lineno);
            continue;
        }

        int taken = 0;
        for (int i = 0; i < g_tool_count; i++)
            taken |= strcmp(g_tools[i].name, entry.name) == 0;
        if (taken) {
            NP_WARN("np_compat_load_tool_list: %s is listed twice, the later line "
                    "(build %s) is skipped", entry.name, entry.build);
            continue;
        }
        if (g_tool_count == g_tool_cap) {
            int cap = g_tool_cap ? g_tool_cap * 2 : 8;
            tool_entry_t *grown = realloc(g_tools, (size_t)cap * sizeof(*grown));
            if (!grown) {
                NP_WARN("np_compat_load_tool_list: out of memory at %s, the rest is skipped",
                        entry.name);
                break;
            }
            g_tools = grown;
            g_tool_cap = cap;
        }

        snprintf(entry.dir, sizeof(entry.dir), "%s/%s", tools_dir, entry.name);
        g_tools[g_tool_count++] = entry;
    }
    fclose(f);
    return g_tool_count;
}

static int listed_tool(const char *name) {
    for (int i = 0; i < g_tool_count; i++)
        if (strcmp(g_tools[i].name, name) == 0) return 1;
    return 0;
}

static const char *runner_flavor(const char *build) {
    const char *flavor = NULL;
    for (int i = 0; i < g_tool_count; i++) {
        if (strcmp(g_tools[i].build, build) != 0) continue;
        if (strcmp(g_tools[i].flavor, "fex") == 0) return "fex";
        flavor = "rosetta";
    }
    return flavor;
}

static int read_word(const char *dir, const char *file, char *out, size_t size) {
    char path[704];
    snprintf(path, sizeof(path), "%s/%s", dir, file);
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    char line[128];
    int got = fgets(line, sizeof(line), f) != NULL;
    fclose(f);
    if (!got) return 0;
    char *s = line + strspn(line, " \t");
    char *nl = strchr(s, '\n');
    if (!nl) return 0;
    size_t n = (size_t)(nl - s);
    while (n && (s[n - 1] == ' ' || s[n - 1] == '\t')) n--;
    if (!n || n >= size) return 0;
    memcpy(out, s, n);
    out[n] = '\0';
    return 1;
}

int np_compat_adopt_tools(const char *tools_dir) {
    g_adopted_count = 0;
    DIR *d = opendir(tools_dir);
    if (!d) return 0;
    struct dirent *e;
    while ((e = readdir(d)) && g_adopted_count < ADOPTED_MAX) {
        const char *name = e->d_name;
        if (name[0] == '.' || !is_token(name, "._-") || strlen(name) >= sizeof(g_adopted[0].name)
            || listed_tool(name))
            continue;

        tool_entry_t t;
        memset(&t, 0, sizeof(t));
        snprintf(t.name, sizeof(t.name), "%s", name);
        snprintf(t.dir, sizeof(t.dir), "%s/%s", tools_dir, name);

        char vdf[704];
        snprintf(vdf, sizeof(vdf), "%s/compatibilitytool.vdf", t.dir);
        if (access(vdf, R_OK) != 0) continue;
        if (!read_word(t.dir, "build", t.build, sizeof(t.build)) || !np_is_build_id(t.build))
            continue;
        const char *runner = runner_flavor(t.build);
        if (!runner) continue;

        char flavor[sizeof(t.flavor)] = "";
        read_word(t.dir, "flavor", flavor, sizeof(flavor));
        snprintf(t.flavor, sizeof(t.flavor), "%s",
                 strcmp(flavor, "fex") == 0 || strcmp(flavor, "rosetta") == 0 ? flavor : runner);

        g_adopted[g_adopted_count++] = t;
        NP_LOG("np_compat_adopt_tools: %s runs build %s (%s)", t.name, t.build, t.flavor);
    }
    closedir(d);
    return g_adopted_count;
}

static int tools_dir_path(char *out, size_t size) {
    const char *home = np_home_dir();
    if (!home) return -1;
    snprintf(out, size, "%s/Library/Application Support/Steam/compatibilitytools.d", home);
    return 0;
}

static void load_tool_list(void) {
    const char *home = np_home_dir();
    char tools_dir[512];
    if (!home || tools_dir_path(tools_dir, sizeof(tools_dir)) != 0) return;

    char path[512];
    snprintf(path, sizeof(path), "%s/Library/Application Support/notproton/tools", home);
    np_compat_load_tool_list(path, tools_dir);
    np_compat_adopt_tools(tools_dir);
}

static void load_tool_list_once(void) {
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    pthread_once(&once, load_tool_list);
}

uint32_t np_compat_manager_tools_max(void) {
    load_tool_list_once();
    return COMPAT_MANAGER_TOOLS_HEADROOM + (uint32_t)(g_tool_count + g_port_count);
}

static int write_tool(const tool_entry_t *tool) {
    if (ensure_dir(tool->dir) != 0) {
        NP_WARN("np_compat_ensure_tool_manifest: cannot create %s", tool->dir);
        return -1;
    }

    char declaration[512];
    snprintf(declaration, sizeof(declaration), TOOL_DECLARATION_FMT,
             tool->name, tool->display);

    char path[768];
    int wrote = 0;

    // Rewritten every launch so field changes take effect. A rescan replaces it in
    // place rather than adding a second copy.
    snprintf(path, sizeof(path), "%s/compatibilitytool.vdf", tool->dir);
    if (write_file(path, declaration, 0) == 0) wrote++;
    else NP_WARN("np_compat_ensure_tool_manifest: failed to write %s", path);

    snprintf(path, sizeof(path), "%s/toolmanifest.vdf", tool->dir);
    if (access(path, F_OK) != 0) {
        if (write_file(path, TOOL_MANIFEST, 0) == 0) wrote++;
        else NP_WARN("np_compat_ensure_tool_manifest: failed to write %s", path);
    }

    // The run script is the shim this project owns and updates, so rewrite it
    // every launch rather than leaving a stale copy behind.
    snprintf(path, sizeof(path), "%s/run", tool->dir);
    if (write_file(path, RUN_SCRIPT, 1) == 0) wrote++;
    else NP_WARN("np_compat_ensure_tool_manifest: failed to write %s", path);

    char line[80];
    snprintf(line, sizeof(line), "%s\n", tool->flavor);
    snprintf(path, sizeof(path), "%s/flavor", tool->dir);
    if (write_file(path, line, 0) == 0) wrote++;
    else NP_WARN("np_compat_ensure_tool_manifest: failed to write %s", path);

    snprintf(line, sizeof(line), "%s\n", tool->build);
    snprintf(path, sizeof(path), "%s/build", tool->dir);
    if (write_file(path, line, 0) == 0) wrote++;
    else NP_WARN("np_compat_ensure_tool_manifest: failed to write %s", path);

    if (wrote > 0)
        NP_LOG("np_compat_ensure_tool_manifest: wrote %d file(s) to %s", wrote, tool->dir);

    return 0;
}

#define RUN_SCRIPT_MARK "\n# notproton CrossOver compatibility tool shim\n"

static int written_here(const char *tool_dir) {
    char path[768];
    snprintf(path, sizeof(path), "%s/flavor", tool_dir);
    if (access(path, F_OK) == 0) return 1;

    snprintf(path, sizeof(path), "%s/run", tool_dir);
    FILE *f = fopen(path, "r");
    if (!f) return 0;
    char head[128];
    size_t got = fread(head, 1, sizeof(head) - 1, f);
    fclose(f);
    head[got] = '\0';
    return strstr(head, RUN_SCRIPT_MARK) != NULL;
}

static void remove_tool(const char *tools_dir, const char *name) {
    char tool_dir[640];
    snprintf(tool_dir, sizeof(tool_dir), "%s/%s", tools_dir, name);
    if (!written_here(tool_dir)) return;

    char path[768];

    static const char *const files[] = {
        "compatibilitytool.vdf", "toolmanifest.vdf", "run", "flavor", "build",
    };

    for (size_t i = 0; i < sizeof(files) / sizeof(files[0]); i++) {
        snprintf(path, sizeof(path), "%s/%s", tool_dir, files[i]);
        unlink(path);
    }

    if (rmdir(tool_dir) == 0)
        NP_LOG("np_compat_ensure_tool_manifest: removed %s", tool_dir);
    else
        NP_WARN("np_compat_ensure_tool_manifest: %s holds files this did not write, "
                "so it stays", tool_dir);
}

static int is_listed(const char *name) {
    for (int i = 0; i < g_tool_count; i++)
        if (strcmp(g_tools[i].name, name) == 0) return 1;
    return 0;
}

static void remove_unlisted_tools(const char *tools_dir) {
    DIR *dir = opendir(tools_dir);
    if (!dir) return;

    struct dirent *e;
    while ((e = readdir(dir)) != NULL) {
        if (strncmp(e->d_name, TOOL_DIR_NAME, strlen(TOOL_DIR_NAME)) != 0) continue;
        if (is_listed(e->d_name)) continue;
        remove_tool(tools_dir, e->d_name);
    }
    closedir(dir);
}

static bool listed_port(const char *name) {
    for (int i = 0; i < g_port_count; i++)
        if (!strcmp(name, g_ports[i].name)) return true;
    return false;
}

bool np_compat_tool_allowed(const char *name, uint32_t appid) {
    if (!name || strncmp(name, PORT_PREFIX, sizeof(PORT_PREFIX) - 1)) return true;
    if (!appid) return false;
    if (!strncmp(name, PORT_PREFIX "any-", sizeof(PORT_PREFIX "any-") - 1))
        return appid < 0x80000000u && listed_port(name);
    char prefix[32];
    snprintf(prefix, sizeof prefix, PORT_PREFIX "%u-", appid);
    return !strncmp(name, prefix, strlen(prefix)) && listed_port(name);
}

// No compatibilitytool.vdf here. Steam's disk scan would offer ports to every Windows game.
static int port_link(const char *dir, const char *file, int remove) {
    char path[PATH_MAX], target[64], existing[64];
    snprintf(path, sizeof path, "%s/%s", dir, file);
    snprintf(target, sizeof target, "../%s", file);
    if (!remove && symlink(target, path) == 0) return 1;
    ssize_t n = readlink(path, existing, sizeof existing);
    if (n != (ssize_t)strlen(target) || memcmp(existing, target, n)) return 0;
    return !remove || unlink(path) == 0;
}

static const char *add_port(const np_conf_rec_t *rec, const char *dir, const char *app) {
    tool_entry_t t = {0};
    if (snprintf(t.name, sizeof t.name, PORT_PREFIX "%s-%s", app, rec->id + strlen("NOTPROTON_")) >= (int)sizeof t.name
        || snprintf(t.display, sizeof t.display, "%s", np_conf_get(rec, "label")) >= (int)sizeof t.display) {
        NP_WARN("native port: tool name or label too long for %s on app %s", rec->id, app);
        return NULL;
    }
    if (listed_port(t.name)) return NULL;
    if (g_port_count == NP_CONF_RECORDS_MAX) return NP_CONF_LIMIT;
    snprintf(t.dir, sizeof t.dir, "%s/%s", dir, t.name);
    struct stat st;
    if ((mkdir(t.dir, 0755) && (errno != EEXIST || lstat(t.dir, &st) || !S_ISDIR(st.st_mode)))
        || !port_link(t.dir, "run", 0) || !port_link(t.dir, "toolmanifest.vdf", 0)) {
        NP_WARN("native port: cannot set up %s", t.dir);
        return NULL;
    }
    tool_entry_t *more = realloc(g_ports, (g_port_count + 1) * sizeof t);
    if (!more) return NP_CONF_NO_MEMORY;
    g_ports = more;
    g_ports[g_port_count++] = t;
    return NULL;
}

typedef struct {
    const char *dir;
    np_conf_rec_t *patterns;
    int count;
} port_context_t;

static const char *port_take(const np_conf_rec_t *rec, void *ctx, const char **detail) {
    port_context_t *ports = ctx;
    if (!np_conf_get(rec, "native_port")) return NULL;
    if (np_conf_get(rec, "present")) {
        // Check all file-based plugins in one pass over the installed games.
        if (!ports->patterns) ports->patterns = calloc(NP_CONF_RECORDS_MAX, sizeof *ports->patterns);
        if (!ports->patterns || !np_conf_rec_copy(&ports->patterns[ports->count], rec))
            return NP_CONF_NO_MEMORY;
        ports->count++;
        return NULL;
    }
    const char *key, *app;
    int scoped = 0;
    for (int it = 0; np_conf_next(rec, &it, &key, &app);) {
        if (strcmp(key, "apps")) continue;
        scoped = 1;
        const char *err = add_port(rec, ports->dir, app);
        if (err) return err;
    }
    return scoped ? NULL : add_port(rec, ports->dir, "any");
}

static int match_ports(const char *appid, const char *game, void *ctx) {
    port_context_t *ports = ctx;
    for (int i = 0; i < ports->count; i++) {
        const np_conf_rec_t *rec = &ports->patterns[i];
        const char *key, *value;
        int match = 1;
        for (int it = 0; np_conf_next(rec, &it, &key, &value);) {
            if (strcmp(key, "apps")) continue;
            match = !strcmp(value, appid);
            if (match) break;
        }
        if (match && np_conf_present(rec, game, 0) && add_port(rec, ports->dir, appid)) return 0;
    }
    return 1;
}

static void write_ports(const char *dir) {
    g_port_count = 0;
    const char *home = np_home_dir();
    char plugins[PATH_MAX], over[PATH_MAX];
    np_support_path(plugins, sizeof plugins, home, "plugins");
    np_config_path(over, sizeof over, home, "plugins");
    const np_conf_sink_t sink = { .record = port_take };
    port_context_t ports = { .dir = dir };
    np_conf_read_dirs(plugins, over, NP_CONF_PLUGIN, &sink, &ports);
    if (ports.count) {
        char steam[PATH_MAX];
        snprintf(steam, sizeof steam, "%s/Library/Application Support/Steam", home);
        np_steam_installs(steam, match_ports, &ports);
    }
    np_conf_recs_free(ports.patterns, ports.count);

    DIR *d = opendir(dir);
    if (!d) return;
    struct dirent *e;
    while ((e = readdir(d))) {
        const char *name = e->d_name;
        if (e->d_type != DT_DIR || strncmp(name, PORT_PREFIX, sizeof(PORT_PREFIX) - 1)) continue;
        if (listed_port(name)) continue;
        char old[PATH_MAX];
        snprintf(old, sizeof old, "%s/%s", dir, name);
        if (port_link(old, "run", 1) && port_link(old, "toolmanifest.vdf", 1))
            rmdir(old);
    }
    closedir(d);
}

static int write_native_tool(const char *tools_dir) {
    char dir[576];
    snprintf(dir, sizeof(dir), "%s/%s", tools_dir, NATIVE_TOOL_NAME);
    if (ensure_dir(dir) != 0) {
        NP_WARN("np_compat_ensure_tool_manifest: cannot create %s", dir);
        return -1;
    }

    char path[704];
    int wrote = 0;

    snprintf(path, sizeof(path), "%s/compatibilitytool.vdf", dir);
    if (write_file(path, NATIVE_TOOL_DECLARATION, 0) == 0) wrote++;
    else NP_WARN("np_compat_ensure_tool_manifest: failed to write %s", path);

    snprintf(path, sizeof(path), "%s/toolmanifest.vdf", dir);
    if (access(path, F_OK) != 0) {
        if (write_file(path, TOOL_MANIFEST, 0) == 0) wrote++;
        else NP_WARN("np_compat_ensure_tool_manifest: failed to write %s", path);
    }

    snprintf(path, sizeof(path), "%s/run", dir);
    if (write_file(path, NATIVE_RUN_SCRIPT, 1) == 0) wrote++;
    else NP_WARN("np_compat_ensure_tool_manifest: failed to write %s", path);

    // No build file, or np_compat_adopt_tools would adopt it.
    snprintf(path, sizeof(path), "%s/flavor", dir);
    if (write_file(path, "native\n", 0) == 0) wrote++;
    else NP_WARN("np_compat_ensure_tool_manifest: failed to write %s", path);

    if (wrote > 0)
        NP_LOG("np_compat_ensure_tool_manifest: wrote %d file(s) to %s", wrote, dir);
    write_ports(dir);
    return 0;
}

int np_compat_ensure_tool_manifest(void) {
    char tools_dir[512];
    if (tools_dir_path(tools_dir, sizeof(tools_dir)) != 0) return -1;

    if (ensure_dir(tools_dir) != 0) {
        NP_WARN("np_compat_ensure_tool_manifest: cannot create %s", tools_dir);
        return -1;
    }

    load_tool_list_once();

    // Needs no runner, so it's written even without a tool list.
    int failed = write_native_tool(tools_dir) != 0;

    if (!g_tool_list_present) return failed ? -1 : 0;

    for (int i = 0; i < g_tool_count; i++)
        failed |= write_tool(&g_tools[i]) != 0;

    remove_unlisted_tools(tools_dir);
    return failed ? -1 : 0;
}

static char g_tool_dir[640];

static void resolve_tool_dir(void) {
    load_tool_list_once();

    if (g_tool_count > 0) {
        snprintf(g_tool_dir, sizeof(g_tool_dir), "%s", g_tools[0].dir);
        return;
    }

    char tools_dir[512];
    if (tools_dir_path(tools_dir, sizeof(tools_dir)) == 0)
        snprintf(g_tool_dir, sizeof(g_tool_dir), "%s/%s", tools_dir, TOOL_DIR_NAME);
}

const char *np_compat_tool_dir(void) {
    static pthread_once_t once = PTHREAD_ONCE_INIT;
    pthread_once(&once, resolve_tool_dir);
    return g_tool_dir[0] ? g_tool_dir : NULL;
}

static const char g_tools_d[] = "/compatibilitytools.d/";

static const char *after_tool_name(const char *at) {
    const char *p = at + sizeof(g_tools_d) - 1, *name = p;
    while (is_name_char(*p, "._-"))
        p++;
    if (p == name || *name == '.') return NULL;
    if (!strncmp(name, NATIVE_TOOL_NAME "/" PORT_PREFIX, sizeof(NATIVE_TOOL_NAME "/" PORT_PREFIX) - 1)) {
        p++;
        while (is_name_char(*p, "._-")) p++;
    }
    if (strncmp(p, "/.", 2) == 0) p += 2;
    return p;
}

int np_compat_runs_tool(const char *cmd) {
    if (!cmd) return 0;

    for (const char *at = strstr(cmd, g_tools_d); at; at = strstr(at + 1, g_tools_d)) {
        const char *p = after_tool_name(at);
        if (!p || strncmp(p, "'/", 2) != 0) continue;
        const char *exe = p += 2;
        while (*p && *p != ' ' && *p != '/' && *p != '\'' && *p != '"')
            p++;
        if (p > exe && (!*p || *p == ' ')) return 1;
    }
    return 0;
}

const char *np_compat_tool_commandline(void) {
    return TOOL_RUN " %verb%";
}

void np_compat_force_enable(void *compat_mgr) {
    if (!compat_mgr) return;

    uint8_t *base = (uint8_t *)compat_mgr;
    uint32_t off = np_compat_enabled_off();
    uint8_t prev = base[off];
    base[off] = 1;

    // Steam polls compat state frequently. Only log the one transition.
    if (!prev)
        NP_LOG("np_compat_force_enable: compat layer force-enabled (this+0x%X: 0 -> 1)",
               off);
}

#define MANAGER_TYPE "14CCompatManager"
static uintptr_t g_manager_vptr;

bool np_compat_is_manager(const void *obj) {
    return obj && g_manager_vptr && *(const uintptr_t *)obj == g_manager_vptr;
}

static uint64_t enabled_getter(void *compat_mgr) {
    // Other callers can land here too, they just get the real value.
    if (!np_compat_is_manager(compat_mgr))
        return ((const uint8_t *)compat_mgr)[np_compat_enabled_off()];
    static const char once = 0;
    if (np_log_first_hit(&once, 0))
        NP_LOG("np_compat_bind_manager: first enabled query, the flag was %u",
               ((const uint8_t *)compat_mgr)[np_compat_enabled_off()]);
    np_compat_force_enable(compat_mgr);
    return 1;
}

// LDRB W0,[X0,#flag] then RET.
static int is_enabled_getter(uintptr_t fn) {
    const uint32_t *w = (const uint32_t *)fn;
    return w[0] == (0x39400000u | (np_compat_enabled_off() << 10)) && w[1] == 0xD65F03C0u;
}

int np_compat_bind_manager(const struct mach_header_64 *mh, intptr_t slide,
                           uintptr_t bis_enabled) {
    uintptr_t text = 0;
    size_t text_sz = 0;
    if (!mh || !bis_enabled ||
        np_get_section_containing(mh, slide, bis_enabled, &text, &text_sz) != 0)
        return 0;
    uintptr_t vptr = np_rtti_vptr(mh, slide, text, text_sz, MANAGER_TYPE);
    if (!vptr) {
        NP_WARN("np_compat_bind_manager: no %s vtable", MANAGER_TYPE);
        return 0;
    }
    g_manager_vptr = vptr;

    // Post-logon calls slot 0 once and skips the compat pass on a 0.
    uintptr_t *slot = (uintptr_t *)vptr;
    uintptr_t fn = *slot;
    if (fn < text || text_sz < 2 * sizeof(uint32_t) ||
        fn - text > text_sz - 2 * sizeof(uint32_t) || !is_enabled_getter(fn)) {
        NP_WARN("np_compat_bind_manager: the first virtual at 0x%lx does not read the "
                "enabled flag at 0x%x, leaving it alone", (unsigned long)fn,
                np_compat_enabled_off());
        return 0;
    }
    if (!np_redirect_code(fn, (void *)enabled_getter, "CCompatManager enabled query")) {
        NP_WARN("np_compat_bind_manager: the enabled query at 0x%lx cannot be redirected",
                (unsigned long)fn);
        return 0;
    }
    NP_LOG("np_compat_bind_manager: enabled query answered here from now on "
           "(vtable 0x%lx, flag 0x%x)", (unsigned long)vptr, np_compat_enabled_off());
    return 1;
}

typedef uint32_t (*fn_GetValidPlatforms)(void *compat_mgr, uint32_t appid);
static fn_GetValidPlatforms g_get_valid_platforms;

void np_compat_set_valid_platforms_fn(uintptr_t get_valid_platforms) {
    g_get_valid_platforms = (fn_GetValidPlatforms)get_valid_platforms;
}

uint32_t np_compat_valid_platforms(void *compat_mgr, uint32_t appid) {
    if (!g_get_valid_platforms || !compat_mgr)
        return 0;
    return g_get_valid_platforms(compat_mgr, appid);
}

typedef uint32_t (*fn_HasOSDepot)(void *depots, void *app, const char *os);
typedef void     (*fn_AddOS)(void *app, const char *os);

static struct {
    fn_HasOSDepot has_depot;
    fn_AddOS      add_os;
    uint32_t      mgr_reg, app_reg, appid_reg, bits_reg, depots_ptr_off, depots_off;
} g_join;

// Borrowed from Steam's Linux rule: GetValidPlatforms adds macOS when an app lists only other systems but ships a macOS depot
uintptr_t np_compat_probe_platform_join(uintptr_t get_valid_platforms) {
    memset(&g_join, 0, sizeof g_join);
    if (!get_valid_platforms) return 0;
    const uintptr_t fn = get_valid_platforms;
    const uint32_t *w = (const uint32_t *)fn;

    int end = 0;
    while (end < 0x100 && w[end] != 0xD65F03C0u) end++;
    if (end == 0x100) {
        NP_WARN("np_compat_probe_platform_join: no RET in 0x%lx", (unsigned long)fn);
        return 0;
    }

    uint32_t appid_reg = 32;
    for (int i = 0; i < 12 && i < end && appid_reg == 32; i++) {
        uint32_t rd, rm;
        if (a64_mov(w[i], &rd, &rm) && rm == 1) appid_reg = rd;
    }

    int found = 0;
    uintptr_t join = 0;
    __typeof__(g_join) pick = {0};
    for (int i = 8; i < end; i++) {
        uint32_t rd = w[i] & 0x1Fu, rn = (w[i] >> 5) & 0x1Fu;
        if ((w[i] & 0xFFFFFC00u) != 0x321D0000u || rn != rd) continue;
        const uintptr_t at = fn + 4u * (uint32_t)(i + 1);

        uintptr_t add_os;
        uint32_t add_arg, app_reg;
        if (!a64_bl(fn + 4u * (uint32_t)(i - 1), w[i - 1], &add_os) ||
            !a64_mov(w[i - 2], &add_arg, &app_reg) || add_arg != 0)
            continue;

        uintptr_t has_depot = 0;
        int depot_bl = 0;
        uint32_t mgr_reg = 32, ptr_off = 0, off = 0;
        for (int j = i - 3; j > 6 && j > i - 24 && !has_depot; j--) {
            uintptr_t target;
            if (!a64_bl(fn + 4u * (uint32_t)j, w[j], &target)) continue;
            uint32_t base = 32, index = 32, app_arg = 32;
            mgr_reg = 32; ptr_off = 0; off = 0;
            for (int k = j - 1; k >= j - 6 && k >= 0; k--) {
                uint32_t a, b, c;
                uintptr_t t;
                if (a64_bl(fn + 4u * (uint32_t)k, w[k], &t)) break;
                if (a64_mov(w[k], &a, &b) && a == 1) app_arg = b;
                else if (a64_add_reg(w[k], &a, &b, &c) && a == 0) { base = b; index = c; }
                else if (a64_movz32(w[k], &a, &b) && a == index) off = b;
                else if (a64_ldr_uimm(w[k], 1, &b, &a, &c) && a == base) { mgr_reg = b; ptr_off = c; }
            }
            if (app_arg == app_reg && mgr_reg != 32 && ptr_off && off) {
                has_depot = target;
                depot_bl = j;
            }
        }
        if (!has_depot) continue;

        uint32_t rt;
        uintptr_t to;
        if (!a64_cbz(fn + 4u * (uint32_t)(depot_bl + 1), w[depot_bl + 1], &rt, &to) ||
            (w[depot_bl + 1] & 0x01000000u) || rt != 0 || to != at)
            continue;
        int skips = 0;
        for (int k = 0; k < depot_bl && !skips; k++) {
            uint32_t r, bit;
            skips = a64_tbz(w[k], &r, &bit) && bit == 3 && a64_tbz_target(fn + 4u * (uint32_t)k, w[k]) == at;
        }
        if (!skips || !a64_callee_saved(mgr_reg) || !a64_callee_saved(app_reg) ||
            !a64_callee_saved(rd))
            continue;

        found++;
        join = at;
        pick.has_depot      = (fn_HasOSDepot)has_depot;
        pick.add_os         = (fn_AddOS)add_os;
        pick.mgr_reg        = mgr_reg;
        pick.app_reg        = app_reg;
        pick.appid_reg      = a64_callee_saved(appid_reg) ? appid_reg : 32;
        pick.bits_reg       = rd;
        pick.depots_ptr_off = ptr_off;
        pick.depots_off     = off;
    }
    if (found != 1) {
        NP_WARN("np_compat_probe_platform_join: %d linux depot block(s) in 0x%lx, leaving macos alone",
                found, (unsigned long)fn);
        return 0;
    }
    g_join = pick;
    NP_LOG("np_compat_probe_platform_join: macos depot check at 0x%lx", (unsigned long)join);
    return join;
}

void np_compat_platform_join(uint64_t *x) {
    if (!g_join.has_depot || !x) return;
    uint32_t bits = (uint32_t)x[g_join.bits_reg];
    if (bits & COMPAT_PLATFORM_MACOS) return;
    uint64_t mgr = x[g_join.mgr_reg];
    void *app = (void *)(uintptr_t)x[g_join.app_reg];
    if (!np_plausible_ptr(mgr) || !app) return;
    uint64_t depots = *(const uint64_t *)(uintptr_t)(mgr + g_join.depots_ptr_off);
    if (!np_plausible_ptr(depots)) return;
    if (!g_join.has_depot((void *)(uintptr_t)(depots + g_join.depots_off), app, "macos")) return;
    g_join.add_os(app, "macos");
    x[g_join.bits_reg] = bits | COMPAT_PLATFORM_MACOS;
    NP_LOG("np_compat_platform_join: app %u ships a macos depot without listing macos, "
           "adding it", g_join.appid_reg < 29 ? (uint32_t)x[g_join.appid_reg] : 0u);
}

typedef void *(*fn_FindToolForTargetApp)(void *compat_mgr, uint32_t appid);
static fn_FindToolForTargetApp g_find_tool_for_app;

void np_compat_set_find_tool_fn(uintptr_t find_tool_for_target_app) {
    g_find_tool_for_app = (fn_FindToolForTargetApp)find_tool_for_target_app;
}

void *np_compat_tool_for_app(void *compat_mgr, uint32_t appid) {
    if (!g_find_tool_for_app || !compat_mgr)
        return NULL;
    return g_find_tool_for_app(compat_mgr, appid);
}

bool np_compat_resolves_no_tool(void *compat_mgr, uint32_t appid) {
    return g_find_tool_for_app && compat_mgr && appid && !g_find_tool_for_app(compat_mgr, appid);
}

// The config argument is a tool-specific string the dropdown has no way to set, and
// the client passes it empty from its own handler.
static fn_FindToolForTargetApp g_chosen_tool;

void np_compat_set_chosen_tool_fn(uintptr_t find_tool_for_target_app) {
    g_chosen_tool = (fn_FindToolForTargetApp)find_tool_for_target_app;
}

void *np_compat_chosen_tool(void *compat_mgr, uint32_t appid) {
    if (!g_chosen_tool || !compat_mgr)
        return NULL;
    return g_chosen_tool(compat_mgr, appid);
}

bool np_compat_would_force(void *compat_mgr, uint32_t appid) {
    if (!compat_mgr || !appid)
        return false;
    uint32_t platforms = np_compat_valid_platforms(compat_mgr, appid);
    return (platforms & COMPAT_PLATFORM_WINDOWS) && !(platforms & COMPAT_PLATFORM_MACOS);
}

typedef void *(*fn_FindMapping)(void *compat_mgr, uint32_t appid);
static fn_FindMapping g_find_mapping;

void np_compat_set_app_mapping_fn(uintptr_t find_mapping) {
    g_find_mapping = (fn_FindMapping)find_mapping;
}

// { const char *name; const char *config; int32_t priority }, owned by the client.
static const char *mapping_name(const void *mapping) {
    const char *const *entry = (const char *const *)mapping;
    if (!entry || !entry[0] || !entry[0][0])
        return NULL;
    return entry[0];
}

const char *np_compat_app_mapping(void *compat_mgr, uint32_t appid) {
    if (!g_find_mapping || !compat_mgr || !appid)
        return NULL;
    return mapping_name(g_find_mapping(compat_mgr, appid));
}

static fn_FindMapping g_get_wildcard;

void np_compat_set_wildcard_fn(uintptr_t get_wildcard_mapping) {
    g_get_wildcard = (fn_FindMapping)get_wildcard_mapping;
}

const char *np_compat_wildcard_mapping(void *compat_mgr, uint32_t appid) {
    if (!g_get_wildcard || !compat_mgr || !appid)
        return NULL;
    return mapping_name(g_get_wildcard(compat_mgr, appid));
}

typedef void (*fn_SetCompatToolMapping)(void *compat_mgr, uint32_t appid,
                                        const char *tool_name, const char *config,
                                        uint32_t priority);
static fn_SetCompatToolMapping g_set_mapping;

void np_compat_set_mapping_fn(uintptr_t set_compat_tool_mapping) {
    g_set_mapping = (fn_SetCompatToolMapping)set_compat_tool_mapping;
}

void np_compat_map_tool(void *compat_mgr, uint32_t appid, const char *tool_name) {
    if (!g_set_mapping || !compat_mgr || !tool_name) {
        NP_ERR("np_compat_map_tool: app %u cannot be mapped to %s", appid,
               tool_name ? tool_name : "no tool");
        return;
    }
    g_set_mapping(compat_mgr, appid, tool_name, "",
                  appid ? COMPAT_MAPPING_PRIORITY_APP
                        : COMPAT_MAPPING_PRIORITY_GLOBAL);
}

typedef void (*fn_YldRegisterTool)(void *compat_mgr, void *tool);
static fn_YldRegisterTool g_yld_register_tool;
typedef void (*fn_PlatFree)(void *ptr);
static fn_PlatFree g_free_tool_path;

void np_compat_set_register_fn(uintptr_t yld_register_tool) {
    g_yld_register_tool = (fn_YldRegisterTool)yld_register_tool;
    g_free_tool_path = (fn_PlatFree)dlsym(RTLD_DEFAULT, "Plat_Free");
    if (!g_free_tool_path)
        NP_WARN("np_compat_set_register_fn: Plat_Free unresolved, temporary tool paths will leak");
}

static void free_tool_paths(uint8_t *tool) {
    // YldRegisterTool fills these CUtlStrings in the caller's entry.
    // These need Plat_Free, not free.
    static const uint32_t offsets[] = {0x98, 0xA0, 0xA8, 0xD0, 0xD8, 0xE0, 0xE8, 0x118};
    if (!g_free_tool_path) return;
    for (size_t i = 0; i < sizeof(offsets) / sizeof(*offsets); i++) {
        void **path = (void **)(tool + np_compat_tool_off(offsets[i]));
        if (*path) g_free_tool_path(*path);
        *path = NULL;
    }
}

static int readable_name(uint64_t p) {
    char buf[64];
    vm_size_t got = 0;
    if (!np_plausible_addr(p)) return 0;
    if (vm_read_overwrite(mach_task_self(), (vm_address_t)p, sizeof(buf), (vm_address_t)buf, &got)
        != KERN_SUCCESS || !got)
        return 0;
    for (vm_size_t i = 0; i < got; i++) {
        if (!buf[i]) return i > 0;
        if ((unsigned char)buf[i] < 0x20 || (unsigned char)buf[i] > 0x7e) return 0;
    }
    return 0;
}

static const uint8_t *g_checked_array;
static uint32_t g_checked_count;
static int g_layout_bad;

static int names_readable(const uint8_t *array, uint32_t count) {
    if (g_layout_bad) return 0;
    if (array == g_checked_array && count == g_checked_count) return 1;
    for (uint32_t i = 0; i < count; i++) {
        const uint8_t *entry = array + (size_t)i * np_compat_tool_stride();
        uint64_t p = *(const uint64_t *)(entry + np_compat_tool_off(COMPAT_TOOL_NAME_OFF));
        if (p && !readable_name(p)) {
            g_layout_bad = 1;
            NP_ERR("np_compat: tool %u of %u has no readable name at +0x%x, so NotProton "
                   "leaves the tool list alone", i, count, np_compat_tool_off(COMPAT_TOOL_NAME_OFF));
            return 0;
        }
    }
    g_checked_array = array;
    g_checked_count = count;
    return 1;
}

const char *np_compat_tool_name(const void *tool) {
    if (!tool || g_layout_bad) return NULL;
    return *(const char *const *)((const uint8_t *)tool + np_compat_tool_off(COMPAT_TOOL_NAME_OFF));
}

static void *g_manager;

void *np_compat_manager(void) {
    return g_manager;
}

static const char *app_tool_name(uint32_t appid) {
    const uint8_t *tool = np_compat_tool_for_app(g_manager, appid);
    const char *name = np_compat_tool_name(tool);
    return is_tool_name(name) ? name : NULL;
}

int np_compat_app_runs_tool(uint32_t appid) {
    return app_tool_name(appid) != NULL;
}

int np_compat_app_runs_any_tool(uint32_t appid) {
    const uint8_t *tool = np_compat_tool_for_app(g_manager, appid);
    if (!tool || g_layout_bad) return 0;
    const char *dir = *(const char *const *)(tool + np_compat_tool_off(COMPAT_TOOL_INSTALL_OFF));
    if (!dir || !np_plausible_addr((uint64_t)(uintptr_t)dir)) return 0;
    for (const char *at = strstr(dir, g_tools_d); at; at = strstr(at + 1, g_tools_d)) {
        const char *p = after_tool_name(at);
        if (p && (!*p || strcmp(p, "/") == 0)) return 1;
    }
    return 0;
}

const char *np_compat_app_tool_dir(uint32_t appid) {
    const char *name = app_tool_name(appid);
    if (!name)
        return NULL;

    load_tool_list_once();
    for (int i = 0; i < g_tool_count; i++) {
        if (strcmp(g_tools[i].name, name) == 0)
            return g_tools[i].dir;
    }
    return NULL;
}

static uint8_t *tool_array(void *compat_mgr, uint32_t *out_count) {
    uint8_t *base = (uint8_t *)compat_mgr;
    uint8_t *array = *(uint8_t **)(base + COMPAT_MANAGER_TOOL_ARRAY_OFF);
    uint32_t count = *(uint32_t *)(base + COMPAT_MANAGER_TOOL_COUNT_OFF);
    if (!array || count > np_compat_manager_tools_max()) {
        // Once, because Steam walks this for every windows-only app as the library
        // redraws and a count this wrong does not correct itself.
        static const char once = 0;
        if (np_log_first_hit(&once, 0))
            NP_ERR("np_compat_registered_tool: the manager reports %u tool(s) at %p, "
                   "which is not a list this reads", count, (const void *)array);
        return NULL;
    }
    if (!names_readable(array, count)) return NULL;
    *out_count = count;
    return array;
}

static void *find_tool(void *compat_mgr, const char *wanted) {
    uint32_t count = 0;
    uint8_t *array = tool_array(compat_mgr, &count);
    for (uint32_t i = 0; array && i < count; i++) {
        uint8_t *entry = array + (size_t)i * np_compat_tool_stride();
        const char *name = *(const char **)(entry + np_compat_tool_off(COMPAT_TOOL_NAME_OFF));
        if (name && strcmp(name, wanted) == 0)
            return entry;
    }
    return NULL;
}

static int oslist_is_macos(const uint8_t *entry, uint32_t off) {
    const char *list = *(const char *const *)(entry + np_compat_tool_off(off));
    return list && strcmp(list, "macos") == 0;
}

size_t np_compat_mac_tools(const char **names, size_t max) {
    uint32_t count = 0;
    uint8_t *array = g_manager ? tool_array(g_manager, &count) : NULL;
    size_t n = 0;
    for (uint32_t i = 0; array && i < count && n < max; i++) {
        const uint8_t *entry = array + (size_t)i * np_compat_tool_stride();
        const char *name = np_compat_tool_name(entry);
        if (name && oslist_is_macos(entry, COMPAT_TOOL_TO_OSLIST_OFF)
            && (oslist_is_macos(entry, COMPAT_TOOL_FROM_OSLIST_OFF)
                || listed_port(name)))
            names[n++] = name;
    }
    return n;
}

void np_compat_register_crossover(void *compat_mgr) {
    static int registered = 0;

    // Every compat query arrives on the instance the properties page reads, which is
    // the one the tool list has to be enumerated from.
    if (compat_mgr)
        g_manager = compat_mgr;

    if (registered || !compat_mgr || !g_yld_register_tool)
        return;
    registered = 1;
    load_tool_list_once();

    // YldRegisterTool copies the entry and its strings. Each buffer carries headroom
    // for a client that inserted a field. to_oslist=macos passes
    // the registration gate, from_oslist=windows intersects the app mask so the
    // dropdown keeps it, and appid 0 marks a manager-local tool the resolver routes
    // to the local run script.
    size_t entry = np_compat_tool_stride() + 64;
    int count = g_tool_count + g_port_count;
    uint8_t *buffers = calloc((size_t)count, entry);
    if (count && !buffers) {
        NP_WARN("np_compat_register_crossover: out of memory, no tool registered");
        return;
    }
    static const char from_oslist[] = "windows";
    static const char to_oslist[]   = "macos";

    for (int i = 0; i < count; i++) {
        const tool_entry_t *t = i < g_tool_count ? &g_tools[i] : &g_ports[i - g_tool_count];

        if (find_tool(compat_mgr, t->name)) {
            NP_LOG("np_compat_register_crossover: %s already registered from disk, "
                   "skipping the runtime entry", t->name);
            continue;
        }

        uint8_t *tool = buffers + (size_t)i * entry;
        memset(tool, 0, entry);
        *(uint32_t *)(tool + np_compat_tool_off(COMPAT_TOOL_FLAGS_OFF)) = COMPAT_TOOL_FLAG_NO_APP;
        *(const char **)(tool + np_compat_tool_off(COMPAT_TOOL_NAME_OFF))              = t->name;
        *(const char **)(tool + np_compat_tool_off(COMPAT_TOOL_DISPLAY_OFF)) = t->display;
        *(const char **)(tool + np_compat_tool_off(COMPAT_TOOL_INSTALL_OFF)) = t->dir;
        *(uint32_t *)(tool + np_compat_tool_off(COMPAT_TOOL_APPID_OFF)) = 0;
        *(const char **)(tool + np_compat_tool_off(COMPAT_TOOL_FROM_OSLIST_OFF)) = from_oslist;
        *(const char **)(tool + np_compat_tool_off(COMPAT_TOOL_TO_OSLIST_OFF))   = to_oslist;

        g_yld_register_tool(compat_mgr, tool);
        free_tool_paths(tool);
        NP_LOG("np_compat_register_crossover: registered %s (build %s) into manager 0x%llx",
               t->name, t->build, (unsigned long long)(uintptr_t)compat_mgr);
    }

    free(buffers);
}

const char *np_compat_fallback_tool_name(void) {
    load_tool_list_once();
    return g_tool_count > 0 ? g_tools[0].name : TOOL_DIR_NAME;
}

// collects every installed tool, the CrossOver build it runs and its architecture target(s).
// The panel needs all three to work out which runner variants it can offer for a game.
size_t np_compat_tool_builds(const char **names, const char **builds, const char **archs,
                             size_t max) {
    load_tool_list_once();
    size_t n = 0;
    for (int i = 0; i < g_tool_count + g_adopted_count && n < max; i++) {
        const tool_entry_t *t = i < g_tool_count ? &g_tools[i] : &g_adopted[i - g_tool_count];
        if (!*t->build) continue;
        names[n] = t->name;
        builds[n] = t->build;
        archs[n] = strcmp(t->flavor, "fex") == 0 ? "aarch64" : "x86_64";
        n++;
    }
    return n;
}

size_t np_compat_tool_flavors(const char **names, const char **flavors, size_t max) {
    load_tool_list_once();
    size_t n = 0;
    for (int i = 0; i < g_tool_count + g_adopted_count && n < max; i++) {
        const tool_entry_t *t = i < g_tool_count ? &g_tools[i] : &g_adopted[i - g_tool_count];
        if (!*t->flavor) continue;
        names[n] = t->name;
        flavors[n] = t->flavor;
        n++;
    }
    if (n < max) {
        names[n] = NATIVE_TOOL_NAME;
        flavors[n++] = "native";
    }
    for (int i = 0; i < g_port_count && n < max; i++) {
        names[n] = g_ports[i].name;
        flavors[n++] = "native";
    }
    return n;
}

size_t np_compat_fex_tools(const char **names, size_t max) {
    load_tool_list_once();
    size_t n = 0;
    for (int i = 0; i < g_tool_count + g_adopted_count; i++) {
        const tool_entry_t *t = i < g_tool_count ? &g_tools[i] : &g_adopted[i - g_tool_count];
        if (strcmp(t->flavor, "fex") != 0) continue;
        if (n == max) {
            static atomic_flag warned = ATOMIC_FLAG_INIT;
            if (!atomic_flag_test_and_set(&warned))
                NP_WARN("np_compat_fex_tools: more than %zu FEX tools, %s and later "
                        "are left out", max, t->name);
            break;
        }
        names[n++] = t->name;
    }
    return n;
}

static np_compat_tool_info_t tool_info(int i) {
    return (np_compat_tool_info_t){ g_tools[i].name, g_tools[i].build, g_tools[i].display,
                                    strcmp(g_tools[i].flavor, "fex") == 0 };
}

size_t np_compat_tools(np_compat_tool_info_t *out, size_t max) {
    load_tool_list_once();
    size_t n = 0;
    for (int i = 0; i < g_tool_count && n < max; i++, n++)
        out[n] = tool_info(i);
    if ((size_t)g_tool_count > max)
        NP_WARN("np_compat_tools: more than %zu tools, %s and later are left out", max,
                g_tools[max].name);
    return n;
}

bool np_compat_tool_by_name(const char *name, size_t n, np_compat_tool_info_t *out) {
    load_tool_list_once();
    for (int i = 0; name && i < g_tool_count; i++) {
        if (strlen(g_tools[i].name) != n || memcmp(g_tools[i].name, name, n) != 0) continue;
        *out = tool_info(i);
        return true;
    }
    return false;
}

void *np_compat_registered_tool(void *compat_mgr) {
    if (!compat_mgr)
        return NULL;

    load_tool_list_once();
    if (g_tool_count == 0)
        return find_tool(compat_mgr, TOOL_DIR_NAME);

    for (int i = 0; i < g_tool_count; i++) {
        void *entry = find_tool(compat_mgr, g_tools[i].name);
        if (entry)
            return entry;
    }
    return NULL;
}
