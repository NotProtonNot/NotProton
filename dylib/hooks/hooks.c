// Hook registration and Dobby installation.

#include "hooks.h"
#include "../core/macho.h"
#include "../feats/webui.h"
#include "../feats/compat.h"
#include "../feats/usershortcuts.h"
#include "../util/log.h"
#include <stdlib.h>
#include <string.h>

extern int DobbyHook(void *address, void *replace_call, void **origin_call);
typedef void (*np_prehook_fn)(void *address, void *ctx);
extern int DobbyInstrument(void *address, np_prehook_fn pre_handler);

int np_hooks_env_lists_label(const char *var, const char *label) {
    const char *list = getenv(var);
    if (!list || !list[0] || !label)
        return 0;

    size_t label_len = strlen(label);
    while (*list) {
        const char *comma = strchr(list, ',');
        size_t field_len = comma ? (size_t)(comma - list) : strlen(list);
        if (field_len == label_len && memcmp(list, label, label_len) == 0)
            return 1;
        if (!comma)
            break;
        list = comma + 1;
    }
    return 0;
}

typedef struct {
    const char        *group;
    int              (*count)(void);
    np_patch_entry_t *(*entries)(void);
} np_hook_group_t;

// webpatch reaches the client through a dyld interpose table, not a resolved
// address, so it has no row here.
static const np_hook_group_t np_groups[] = {
    { "compat", np_hooks_compat_count, np_hooks_compat_defs },
    { "webui",  np_hooks_webui_count,  np_hooks_webui_defs  },
    { "launch", np_hooks_launch_count, np_hooks_launch_defs },
    { "ceg",    np_hooks_ceg_count,    np_hooks_ceg_defs    },
    { "playing", np_hooks_playing_count, np_hooks_playing_defs },
};

static const np_hook_group_t np_steamservice_groups[] = {
    { "ceg", np_hooks_ceg_service_count, np_hooks_ceg_service_defs },
};

static const np_hook_group_t np_steamui_groups[] = {
    { "shortcut", np_hooks_shortcut_count,        np_hooks_shortcut_defs        },
    { "icon",     np_hooks_icon_count,            np_hooks_icon_defs            },
    { "bundle",   np_hooks_shortcut_bundle_count, np_hooks_shortcut_bundle_defs },
};

#define NP_ENTRY_OFF (-1)

// Installs one entry. Returns 1 when the patch lands, 0 when it is skipped or fails.
static int np_apply_entry(np_resolve_result_t *resolved, const char *group,
                          np_patch_entry_t *e) {
    if (np_hooks_env_lists_label("NOTPROTON_DISABLE", e->label)) {
        NP_WARN("[%s] %s: DISABLED via NOTPROTON_DISABLE", group, e->label);
        return 0;
    }

    uintptr_t addr = e->address ? e->address
                   : e->signature ? np_lookup_address(resolved, e->signature) : 0;
    if (!addr && e->optional) {
        NP_LOG("[%s] %s: optional and unresolved, left off", group, e->label);
        return NP_ENTRY_OFF;
    }
    if (!addr) {
        NP_WARN("[%s] %s: unresolved, cannot install", group, e->label);
        return 0;
    }

    int prehook = (e->mode == NP_PATCH_PREHOOK);
    int rc = prehook ? DobbyInstrument((void *)addr, (np_prehook_fn)e->entry)
                     : DobbyHook((void *)addr, e->entry, e->trampoline);
    if (rc == 0) {
        NP_LOG("[%s] %s: %s @ %p", group, e->label,
               prehook ? "instrumented" : "hooked", (void *)addr);
        return 1;
    }

    // Dobby patches the target before reporting the error and never registers the
    // entry, so the patch cannot be lifted.
    NP_ERR("[%s] %s: %s failed (ret=%d) @ %p, target may stay patched with no original; "
           "the hook degrades instead of calling it",
           group, e->label, prehook ? "DobbyInstrument" : "DobbyHook", rc, (void *)addr);
    return 0;
}

static int install_groups(const np_hook_group_t *groups, size_t n_groups,
                          np_resolve_result_t *resolved, int *total_out) {
    int total  = 0;
    int landed = 0;

    for (size_t g = 0; g < n_groups; g++) {
        const np_hook_group_t *group = &groups[g];
        np_patch_entry_t *entries = group->entries();
        int n = group->count();
        for (int i = 0; i < n; i++) {
            int rc = np_apply_entry(resolved, group->group, &entries[i]);
            if (rc == NP_ENTRY_OFF)
                continue;
            total++;
            landed += rc;
        }
    }

    if (total_out)
        *total_out = total;
    return landed;
}

int np_hooks_install_steamui(const struct mach_header_64 *mh, intptr_t slide,
                             const char *image_path, np_resolve_result_t *resolved,
                             int *total_out) {
    (void)slide;
    (void)image_path;
    np_hooks_shortcut_bundle_bind(mh);

    int total  = 0;
    int landed = install_groups(np_steamui_groups,
                                sizeof(np_steamui_groups) / sizeof(np_steamui_groups[0]),
                                resolved, &total);

    if (total_out)
        *total_out = total;
    NP_LOG("hooks: steamui %d/%d installed", landed, total);
    return landed;
}

int np_hooks_install_steamservice(const struct mach_header_64 *mh, intptr_t slide,
                                  const char *image_path, np_resolve_result_t *resolved,
                                  int *total_out) {
    (void)mh;
    (void)slide;
    int total  = 0;
    int landed = 0;
    if (np_hooks_ceg_bind_service(image_path,
            np_lookup_address(resolved, "CWorkItemFunctionCall::ThreadProcess"))) {
        landed = install_groups(np_steamservice_groups,
                                sizeof(np_steamservice_groups) / sizeof(np_steamservice_groups[0]),
                                resolved, &total);
        if (landed == total && total > 0)
            np_hooks_ceg_service_installed();
    }

    if (total_out)
        *total_out = total;
    NP_LOG("hooks: steamservice %d/%d installed", landed, total);
    return landed;
}

int np_hooks_install_all(const struct mach_header_64 *mh, intptr_t slide,
                         np_resolve_result_t *resolved, int *total_out) {
    np_hooks_compat_set_helpers(
        np_lookup_address(resolved, "CCompatManager::YldRegisterTool"),
        np_lookup_address(resolved, "CCompatManager::GetValidPlatforms"),
        np_lookup_address(resolved, "CCompatManager::FindToolForTargetApp"),
        np_lookup_address(resolved, "CCompatManager::SetCompatToolMapping"),
        np_lookup_address(resolved, "CCompatManager::FindMapping"),
        np_lookup_address(resolved, "CCompatManager::GetWildcardMapping"));

    np_compat_probe_tool_layout(
        np_lookup_address(resolved, "CCompatManager::ResolveCompatToolForApp.local_redirect"),
        np_lookup_address(resolved, "CCompatManager::GetOSListOverrideForApp.oslist_gate"));
    np_compat_probe_head_shift(np_lookup_address(resolved, "CCompatManager::YldRegisterTool"));
    np_compat_probe_enabled_off(
        np_lookup_address(resolved, "CCompatManager::BIsCompatibilityToolEnabled"));
    np_compat_bind_manager(mh, slide,
        np_lookup_address(resolved, "CCompatManager::BIsCompatibilityToolEnabled"));
    np_compat_probe_windows_only_off(
        np_lookup_address(resolved, "CCompatManager::GetWildcardMapping"),
        np_lookup_address(resolved, "CCompatManager::WindowsOnlyLookup"));
    np_usershortcuts_bind(mh, slide,
        np_lookup_address(resolved, "CUserShortcuts::SetShortcutExe"));
    np_hooks_ceg_probe_job(
        np_lookup_address(resolved, "CClientDRMDownloadJob::ExtractGUIDsFromFile"));
    np_hooks_playing_probe(np_lookup_address(resolved, "CUser::ReportGamesPlayed"));

    uintptr_t register_fn = np_lookup_address(resolved,
                                             "CWebUIJobDispatcher::RegisterHandler");
    uintptr_t dispatch_fn = np_lookup_address(resolved, "CWebUITransport::DispatchJob");

    np_webui_init(mh, slide, register_fn, dispatch_fn,
                  np_lookup_address(resolved, "CWebUIMsgJob::SendResponse"));
    np_webui_dump_routes();
    np_hooks_webui_bind(mh, slide, register_fn, dispatch_fn);

    int total  = 0;
    int landed = install_groups(np_groups, sizeof(np_groups) / sizeof(np_groups[0]),
                                resolved, &total);

    np_hooks_compat_publish_originals();

    if (total_out)
        *total_out = total;
    NP_LOG("hooks: %d/%d installed", landed, total);
    return landed;
}
