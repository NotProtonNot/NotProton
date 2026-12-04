#define NP_PATCHCHECK
#include "../plugin_host.c"
#include "check.h"

#include <pthread.h>
#include <stdatomic.h>

__attribute__((noinline)) int np_write_target(void) { return 1; }

static int (*volatile target)(void) = np_write_target;
static atomic_int stop;

static void *call(void *arg) {
    (void)arg;
    while (!atomic_load(&stop)) target();
    return NULL;
}

int main(void) {
    (void)run;
#if defined(__arm64__)
    static const unsigned char two[] = { 0x40, 0x00, 0x80, 0x52, 0xc0, 0x03, 0x5f, 0xd6 };
#else
    static const unsigned char two[] = { 0xb8, 0x02, 0x00, 0x00, 0x00, 0xc3 };
#endif
    pthread_t t[4];
    for (int i = 0; i < 4; i++) pthread_create(&t[i], NULL, call, NULL);
    usleep(50000);
    int wrote = write_bytes((uintptr_t)np_write_target, two, sizeof two);
    usleep(50000);
    atomic_store(&stop, 1);
    for (int i = 0; i < 4; i++) pthread_join(t[i], NULL);
    expect("code another thread is running is patched without stopping it", wrote && target() == 2 ? 0 : 1,
           "", 0, NULL, 0);
    return finish("writecheck", "patches land under running threads");
}
