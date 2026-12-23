/* End-to-end host latency harness for all four SapiDroid engine families.
 *
 * Runs the real engine libraries (the same C code the JNI bridge calls) against real voice data and
 * measures, per utterance:
 *   ttfp  - time from the engine speak call to the first PCM callback (first sample ready)
 *   total - time from the engine call until speaking returns
 *   first - samples in the first callback
 * It also digests every PCM sample (FNV-1a 64) so a before/after build can be checked bit for bit.
 *
 * Voice data is not in the repository. Pass the folders holding it; they are never written.
 *
 *   TTS_BENCH_SAPI4_DIR  folder with msttssyn.dll and *.vce / *.cfg files
 *   TTS_BENCH_SAPI5_DIR  folder with Sam.spd ... r1033tts.LXA
 *   TTS_BENCH_ANNA_DIR   folder with M1033DSK.*
 *   TTS_BENCH_ONECORE_DIR folder with M1033<Voice>.* and MSTTSLocEnUS.dat
 *
 * Usage: tts_bench <voice> [text] [rounds] (the engine is fixed at compile time)
 *   voice:  sapi4 mode name ("Sam", "Mary in Hall"), sapi5 ("Sam"), anna ("Anna"),
 *           onecore ("David", "Zira", "Mark", "Eva", "Sarah", "Matilda", ...)
 */
#define _POSIX_C_SOURCE 200809L
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#ifdef TTS_ENGINE_SAPI4
#include "sapi4tts.h"
#elif defined(TTS_ENGINE_SAPI5)
#include "sam_tts.h"
#elif defined(TTS_ENGINE_ANNA)
#include "anna_tts.h"
#else
#include "zira_tts.h"
#endif

static double now_s(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)t.tv_sec + 1e-9 * (double)t.tv_nsec;
}

typedef struct {
    double call_start, first_pcm, call_end;
    int saw_first;
    long samples, blocks;
    uint64_t digest;
    int calls;
} run_t;

static uint64_t fnv(uint64_t h, const void *p, size_t n)
{
    const unsigned char *b = (const unsigned char *)p;
    for (size_t i = 0; i < n; i++) {
        h ^= b[i];
        h *= 1099511628211ull;
    }
    return h;
}

/* Each engine callback shares this signature through a tiny adapter. */
static int on_audio(const int16_t *pcm, size_t n, void *user)
{
    run_t *r = (run_t *)user;
    if (!r->saw_first) {
        r->saw_first = 1;
        r->first_pcm = now_s() - r->call_start;
    }
    r->digest = fnv(r->digest, pcm, n * sizeof(*pcm));
    r->samples += (long)n;
    r->blocks++;
    return 0;
}

static void sort_d(double *a, int n)
{
    for (int i = 1; i < n; i++) {
        double v = a[i];
        int j = i - 1;
        while (j >= 0 && a[j] > v) {
            a[j + 1] = a[j];
            j--;
        }
        a[j + 1] = v;
    }
}

static void close_engine(void *handle)
{
#ifdef TTS_ENGINE_SAPI4
    s4_close(handle);
#elif defined(TTS_ENGINE_SAPI5)
    sam_tts_close(handle);
#elif defined(TTS_ENGINE_ANNA)
    anna_tts_close(handle);
#else
    zira_tts_close(handle);
#endif
}

static double pct(const double *sorted, int n, double p)
{
    int idx = (int)(p * (double)(n - 1) + 0.5);
    if (idx < 0) idx = 0;
    if (idx >= n) idx = n - 1;
    return sorted[idx];
}

int main(int argc, char **argv)
{
    if (argc < 2) {
        fprintf(stderr, "usage: %s <voice> [text] [rounds]\n", argv[0]);
        return 2;
    }
#ifdef TTS_ENGINE_SAPI4
    const char *engine = "sapi4";
#elif defined(TTS_ENGINE_SAPI5)
    const char *engine = "sapi5";
#elif defined(TTS_ENGINE_ANNA)
    const char *engine = "anna";
#else
    const char *engine = "onecore";
#endif
    const char *voice = argv[1];
    const char *text = argc > 2 ? argv[2] : "Hello, this is a latency test.";
    int rounds = argc > 3 ? atoi(argv[3]) : 25;
    if (rounds < 1) rounds = 1;

    char err[256] = {0};
    double t_open0 = now_s();
    void *handle = NULL;
    int sample_rate = 16000;
#ifdef TTS_ENGINE_SAPI4
    const char *dir = getenv("TTS_BENCH_SAPI4_DIR");
    if (!dir) { fprintf(stderr, "set TTS_BENCH_SAPI4_DIR\n"); return 2; }
    char dll[1200];
    snprintf(dll, sizeof dll, "%s/msttssyn.dll", dir);
    if (s4_init(dll) != 0) { fprintf(stderr, "s4_init(dll) failed\n"); return 1; }
    handle = s4_open(dir, voice, err, sizeof err);
    if (!handle) { fprintf(stderr, "s4_open: %s\n", err); return 1; }
    sample_rate = s4_sample_rate(handle);
#elif defined(TTS_ENGINE_SAPI5)
    const char *dir = getenv("TTS_BENCH_SAPI5_DIR");
    if (!dir) { fprintf(stderr, "set TTS_BENCH_SAPI5_DIR\n"); return 2; }
    handle = sam_tts_open(dir, voice, err, sizeof err);
    if (!handle) { fprintf(stderr, "sam_tts_open: %s\n", err); return 1; }
    sample_rate = sam_tts_sample_rate(handle);
#elif defined(TTS_ENGINE_ANNA)
    const char *dir = getenv("TTS_BENCH_ANNA_DIR");
    if (!dir) { fprintf(stderr, "set TTS_BENCH_ANNA_DIR\n"); return 2; }
    handle = anna_tts_open(dir, err, sizeof err);
    if (!handle) { fprintf(stderr, "anna_tts_open: %s\n", err); return 1; }
#else
    const char *dir = getenv("TTS_BENCH_ONECORE_DIR");
    if (!dir) { fprintf(stderr, "set TTS_BENCH_ONECORE_DIR\n"); return 2; }
    handle = zira_tts_open(dir, voice, err, sizeof err);
    if (!handle) { fprintf(stderr, "zira_tts_open: %s\n", err); return 1; }
#endif
    double t_open = now_s() - t_open0;

    double *ttfp = calloc((size_t)rounds, sizeof(double));
    double *tot = calloc((size_t)rounds, sizeof(double));
    if (!ttfp || !tot) {
        fprintf(stderr, "out of memory\n");
        free(ttfp); free(tot);
        close_engine(handle);
        return 1;
    }
    uint64_t all_digest = 1469598103934665603ull;
    uint64_t ref_digest = 0;
    long ref_samples = 0, ref_blocks = 0;
    double cold_ttfp = 0, cold_total = 0;
    int fail = 0, stable = 1;
    int warm = 3;

    for (int r = 0; r < rounds + warm; r++) {
        run_t run;
        memset(&run, 0, sizeof run);
        run.digest = 1469598103934665603ull;
        run.call_start = now_s();
#ifdef TTS_ENGINE_SAPI4
        int rc = s4_speak(handle, text, 0, on_audio, &run);
#elif defined(TTS_ENGINE_SAPI5)
        sam_callbacks cb = { on_audio, NULL, &run };
        int rc = sam_tts_speak(handle, text, 0, &cb);
#elif defined(TTS_ENGINE_ANNA)
        anna_callbacks cb = { on_audio, NULL, &run };
        int rc = anna_tts_speak(handle, text, 0, &cb);
#else
        zira_callbacks cb = { on_audio, NULL, &run };
        int rc = zira_tts_speak(handle, text, 0, &cb);
#endif
        run.call_end = now_s();
        if (rc != 0 || run.samples <= 0 || !run.saw_first) {
            fprintf(stderr, "speak failed rc=%d samples=%ld\n", rc, run.samples);
            fail = 1;
            break;
        }
        all_digest = fnv(all_digest, &run.digest, sizeof run.digest);
        if (r == 0) {
            cold_ttfp = run.first_pcm;
            cold_total = run.call_end - run.call_start;
            ref_digest = run.digest;
            ref_samples = run.samples;
            ref_blocks = run.blocks;
        } else if (run.digest != ref_digest || run.samples != ref_samples || run.blocks != ref_blocks) {
            stable = 0;
        }
        if (r >= warm) {
            ttfp[r - warm] = run.first_pcm;
            tot[r - warm] = run.call_end - run.call_start;
        }
    }

    if (fail) {
        free(ttfp); free(tot);
        close_engine(handle);
        return 1;
    }
    double *ttfp_s = malloc(sizeof(double) * (size_t)rounds);
    double *tot_s = malloc(sizeof(double) * (size_t)rounds);
    if (!ttfp_s || !tot_s) {
        fprintf(stderr, "out of memory\n");
        free(ttfp); free(tot); free(ttfp_s); free(tot_s);
        close_engine(handle);
        return 1;
    }
    memcpy(ttfp_s, ttfp, sizeof(double) * (size_t)rounds);
    memcpy(tot_s, tot, sizeof(double) * (size_t)rounds);
    sort_d(ttfp_s, rounds);
    sort_d(tot_s, rounds);
    printf("{\"engine\":\"%s\",\"voice\":\"%s\",\"rate\":%d,\"open_ms\":%.3f,"
           "\"cold_ttfp_ms\":%.3f,\"cold_total_ms\":%.3f,"
           "\"ttfp_median_ms\":%.3f,\"ttfp_p95_ms\":%.3f,\"ttfp_min_ms\":%.3f,"
           "\"total_median_ms\":%.3f,\"total_p95_ms\":%.3f,"
           "\"samples\":%ld,\"blocks\":%ld,\"stable\":%s,\"digest\":\"%016llx\",\"all_digest\":\"%016llx\"}\n",
           engine, voice, sample_rate, t_open * 1e3,
           cold_ttfp * 1e3, cold_total * 1e3,
           pct(ttfp_s, rounds, 0.5) * 1e3, pct(ttfp_s, rounds, 0.95) * 1e3, pct(ttfp_s, rounds, 0.0) * 1e3,
           pct(tot_s, rounds, 0.5) * 1e3, pct(tot_s, rounds, 0.95) * 1e3,
           ref_samples, ref_blocks, stable ? "true" : "false",
           (unsigned long long)ref_digest, (unsigned long long)all_digest);
    free(ttfp);
    free(tot);
    free(ttfp_s);
    free(tot_s);
    close_engine(handle);
    return 0;
}
