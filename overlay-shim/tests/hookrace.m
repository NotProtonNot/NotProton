// Threads that see a class first at the same moment must hook it once.
#import "../overlay_shim.m"
#import "check.h"

#import <pthread.h>

#define THREADS 8
#define ROUNDS 2000

static id racer;
static int ready;
static int go;
static int unhooked;

static void original_set_pipeline(id self, SEL selector, id state)
{
	(void)self, (void)selector, (void)state;
}

static void original_end(id self, SEL selector)
{
	(void)self, (void)selector;
}

static void *race(void *arg)
{
	__atomic_add_fetch(&ready, 1, __ATOMIC_RELEASE);
	while (!__atomic_load_n(&go, __ATOMIC_ACQUIRE))
		;
	ensure_encoder_hooks(racer);
	if (class_getMethodImplementation(object_getClass(racer), @selector(endEncoding)) !=
	    (IMP)hook_end_encoding)
		__atomic_store_n(&unhooked, 1, __ATOMIC_RELAXED);
	return arg;
}

int main(void)
{
	freopen("/dev/null", "w", stderr);

	for (int round = 0; round < ROUNDS; round++) {
		char name[32];
		snprintf(name, sizeof(name), "RaceEncoder%d", round);
		Class fresh = objc_allocateClassPair([NSObject class], name, 0);
		class_addMethod(fresh, @selector(setRenderPipelineState:), (IMP)original_set_pipeline, "v@:@");
		class_addMethod(fresh, @selector(endEncoding), (IMP)original_end, "v@:");
		objc_registerClassPair(fresh);

		racer = [[fresh alloc] init];
		encoder_class = Nil;
		ready = go = 0;

		pthread_t threads[THREADS];
		for (int i = 0; i < THREADS; i++)
			CHECK(pthread_create(&threads[i], NULL, race, NULL) == 0, "no thread");
		while (__atomic_load_n(&ready, __ATOMIC_ACQUIRE) != THREADS)
			;
		__atomic_store_n(&go, 1, __ATOMIC_RELEASE);
		for (int i = 0; i < THREADS; i++)
			pthread_join(threads[i], NULL);

		CHECK(next_end_encoding == original_end, "round %d: endEncoding hook calls itself", round);
		CHECK(next_set_pipeline_state == original_set_pipeline,
		      "round %d: setRenderPipelineState hook calls itself", round);
		CHECK(!unhooked, "round %d: a thread went on before the hooks were in", round);
		[racer release];
	}
	return 0;
}
