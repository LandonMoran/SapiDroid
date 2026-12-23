/* SAPI 4 engine lifetime: open/close releases per-engine buffers and word slots, and a failed open is
 * transactional (no slot reserved, no stale state). Needs the voice data directory in TTS_BENCH_SAPI4_DIR.
 *
 * The slot-reuse half runs anywhere the voice files exist. For the allocation-failure half, build with
 *   -DS4_TEST_WRAP_ALLOC -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc
 * and run under ASan/LSan to also prove that a failed s4_open leaks nothing.
 */
#include "sapi4tts.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef S4_TEST_WRAP_ALLOC
static long allocs, fail_at;
extern void *__real_malloc(size_t n);
extern void *__real_calloc(size_t n, size_t s);
extern void *__real_realloc(void *p, size_t n);
void *__wrap_malloc(size_t n) { allocs++; return fail_at && allocs == fail_at ? NULL : __real_malloc(n); }
void *__wrap_calloc(size_t n, size_t s) { allocs++; return fail_at && allocs == fail_at ? NULL : __real_calloc(n, s); }
void *__wrap_realloc(void *p, size_t n) { allocs++; return fail_at && allocs == fail_at ? NULL : __real_realloc(p, n); }
#endif

static int sink(const int16_t *pcm, size_t n, void *user) { (void)pcm; (void)n; (void)user; return 0; }

int main(void) {
    const char *dir = getenv("TTS_BENCH_SAPI4_DIR");
    char path[1200], err[256];
    if (!dir || !*dir) return 0;                    /* voice data is not in the repository */
    snprintf(path, sizeof path, "%s/msttssyn.dll", dir);
    if (s4_init(path) < 0) return 0;

    /* speaking followed by close must free everything without a double free */
    s4_engine *e = s4_open(dir, "Sam", err, sizeof err);
    if (!e) { fprintf(stderr, "sapi4_lifecycle_test: first open failed: %s\n", err); return 1; }
    if (s4_speak(e, "Hello.", 0, sink, NULL) != 0) { fprintf(stderr, "sapi4_lifecycle_test: speak failed\n"); return 1; }
    s4_close(e);

    /* word-object slots must be released on close, not consumed for the life of the process */
    for (int i = 0; i < 140; i++) {
        e = s4_open(dir, "Sam", err, sizeof err);
        if (!e) {
            fprintf(stderr, "sapi4_lifecycle_test: open %d failed after close: %s\n", i, err);
            return 1;
        }
        s4_close(e);
    }

#ifdef S4_TEST_WRAP_ALLOC
    /* Force late allocations in s4_open to fail; no failure may consume an engine slot. */
    long start = allocs;
    e = s4_open(dir, "Sam", err, sizeof err);
    if (!e) { fprintf(stderr, "sapi4_lifecycle_test: probe open failed: %s\n", err); return 1; }
    s4_close(e);
    long n_alloc = allocs - start;
    if (n_alloc < 32) { fprintf(stderr, "sapi4_lifecycle_test: too few allocations (%ld)\n", n_alloc); return 1; }
    int failed = 0;
    for (int i = 0; i < 140; i++) {
        start = allocs;
        fail_at = start + n_alloc - 6;
        e = s4_open(dir, "Sam", err, sizeof err);
        fail_at = 0;
        if (e) s4_close(e);
        else failed++;
    }
    if (failed == 0) { fprintf(stderr, "sapi4_lifecycle_test: failure injection did not fail\n"); return 1; }
    e = s4_open(dir, "Sam", err, sizeof err);
    if (!e) { fprintf(stderr, "sapi4_lifecycle_test: open failed after %d failed opens: %s\n", failed, err); return 1; }
    s4_close(e);
#endif
    return 0;
}
