// The per-game copy of winemac.so is the common entry point for FEX, Rosetta
// and child processes that never load Steam. Forward Wine's two Unix calls.
#include <dlfcn.h>
#include <limits.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef int32_t (*NPWineCall)(void *);
static const NPWineCall *native_calls, *wow64_calls;
static pthread_once_t load_once = PTHREAD_ONCE_INIT;
extern void np_game_space_install(void);

static void load_driver(void)
{
    Dl_info info;
    char path[PATH_MAX], *name;
    if (!dladdr((const void *)load_driver, &info) || !realpath(info.dli_fname, path) ||
        !(name = strrchr(path, '/'))) return;
    size_t room = sizeof(path) - (size_t)(++name - path);
    if (strlcpy(name, "winemac.notproton-original.so", room) >= room) return;
    // D3DMetal looks up macdrv_functions in the process when it creates a
    // swap chain. Keep the runner's own table visible, including on Rosetta.
    void *module = dlopen(path, RTLD_NOW | RTLD_GLOBAL);
    if (!module) { fprintf(stderr, "NotProton: cannot load Wine Mac driver: %s\n", dlerror()); return; }
    native_calls = dlsym(module, "__wine_unix_call_funcs");
    wow64_calls = dlsym(module, "__wine_unix_call_wow64_funcs");
    if (getenv("NOTPROTON_GAME_SESSION")) np_game_space_install();
}

static int32_t forward(void *params, int wow64, int index)
{
    pthread_once(&load_once, load_driver);
    const NPWineCall *table = wow64 ? wow64_calls : native_calls;
    if (!table || !table[index]) return (int32_t)0xc0000001;
    return table[index](params);
}
static int32_t init(void *p) { return forward(p, 0, 0); }
static int32_t quit(void *p) { return forward(p, 0, 1); }
static int32_t init32(void *p) { return forward(p, 1, 0); }
static int32_t quit32(void *p) { return forward(p, 1, 1); }

__attribute__((visibility("default"))) const NPWineCall __wine_unix_call_funcs[] = { init, quit };
__attribute__((visibility("default"))) const NPWineCall __wine_unix_call_wow64_funcs[] = { init32, quit32 };
