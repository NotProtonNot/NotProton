#ifndef NOTPROTON_CORE_ISLAND_H
#define NOTPROTON_CORE_ISLAND_H

#include <mach-o/loader.h>
#include <stddef.h>
#include <stdint.h>

// Writes `n` instructions at `at` while their pages stay executable, returns 1 on success.
int np_patch_code(uintptr_t at, const uint32_t *words, size_t n);

// Redirects the instruction at `site` to `target`, returns 1 on success.
int np_redirect_code(uintptr_t site, void *target, const char *what);

// Hooks `symbol`'s stub (`foo`, not `_foo`). Fails if direct_ok is 0 and something skips the stub.
int np_redirect_import(const struct mach_header_64 *mh, intptr_t slide, const char *symbol,
                       void *target, void **original, int direct_ok);

// Exported for islandcheck.

// Returns the slot an adrp/ldr/br x16 stub loads from, or 0 for any other stub.
uintptr_t np_stub_slot(const uint32_t *stub, uintptr_t pc);

// Returns how many places load `slot` without going through the stub.
size_t np_direct_slot_loads(const struct mach_header_64 *mh, intptr_t slide, uintptr_t slot);

#endif // NOTPROTON_CORE_ISLAND_H
