#define NP_PATCHCHECK
#include "../plugin_host.c"
#include "check.h"

#include <pthread.h>
#include <stdatomic.h>

__attribute__((noinline)) int np_write_target(void) { return 1; }

static int (*volatile target)(void) = np_write_target;
static atomic_int stop, saw;

static void *call(void *arg) {
    (void)arg;
    int r = 0;
    while (!atomic_load(&stop)) r = target();
    atomic_store(&saw, r);
    return NULL;
}

int main(void) {
    (void)run;
#if defined(__arm64__)
    static const unsigned char two[] = { 0x40, 0x00, 0x80, 0x52, 0xc0, 0x03, 0x5f, 0xd6 };
    const int live = 1;
#else
    // Rosetta aborts in its own mprotect when a page it is running gets written, so patch before the threads start
    static const unsigned char two[] = { 0xb8, 0x02, 0x00, 0x00, 0x00, 0xc3 };
    const int live = 0;
#endif
    pthread_t t[4];
    int wrote = 0;
    if (!live) wrote = write_bytes((uintptr_t)np_write_target, two, sizeof two);
    for (int i = 0; i < 4; i++) pthread_create(&t[i], NULL, call, NULL);
    usleep(50000);
    if (live) wrote = write_bytes((uintptr_t)np_write_target, two, sizeof two);
    usleep(50000);
    atomic_store(&stop, 1);
    for (int i = 0; i < 4; i++) pthread_join(t[i], NULL);
    expect(live ? "code another thread is running is patched without stopping it"
                : "patched code is what other threads run",
           wrote && target() == 2 && atomic_load(&saw) == 2 ? 0 : 1, "", 0, NULL, 0);
    return finish("writecheck", live ? "patches land under running threads" : "patches land before threads run");
}
