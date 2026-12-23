/* onecore_audit_oom_test - allocation failures in Sonic, Wave and excitation must not crash.
 * Link with -Wl,--wrap=realloc,--wrap=calloc and all OneCore engine sources. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "zb.h"
#include "zb_internal.h"
#include "zb_sonic.h"

static int fail_realloc_at, realloc_calls, fail_calloc_at, calloc_calls;
void *__real_realloc(void *p, size_t n);
void *__real_calloc(size_t a, size_t b);
void *__wrap_realloc(void *p, size_t n)
{
    realloc_calls++;
    if (fail_realloc_at && realloc_calls == fail_realloc_at) return NULL;
    return __real_realloc(p, n);
}
void *__wrap_calloc(size_t a, size_t b)
{
    calloc_calls++;
    if (fail_calloc_at && calloc_calls == fail_calloc_at) return NULL;
    return __real_calloc(a, b);
}

static int test_sonic_oom(void)
{
    ZbSonic *s = zb_sonic_create(16000);
    short in[1000];
    int rc;
    if (!s) return 1;
    memset(in, 0, sizeof in);
    fail_realloc_at = 1; realloc_calls = 0;
    rc = zb_sonic_write(s, in, 1000);
    fail_realloc_at = 0;
    zb_sonic_free(s);
    if (rc != -1) { fprintf(stderr, "sonic write OOM not reported: %d\n", rc); return 1; }
    return 0;
}

static int test_excitation_oom(void)
{
    ZbVoice v;
    ZbUtt u;
    ZbPhone ph;
    int dur[5] = {1, 0, 0, 0, 0};
    float f0[1] = {0}, lsf[24] = {0}, gain[1] = {0};
    short pcm[80];
    memset(&v, 0, sizeof v);
    memset(&u, 0, sizeof u);
    memset(&ph, 0, sizeof ph);
    v.rate = 16000; v.shift = 80;
    v.cfg.rate_adj = 100; v.cfg.sps_volume_adj = 100;
    v.cfg.sh_iters = 0; v.cfg.sh_intervals = 0;
    zb_vocoder_init(&v);
    ph.c.volume = 100;
    u.nphone = 1; u.ph = &ph;
    memset(pcm, 0x55, sizeof pcm);
    fail_calloc_at = 3; calloc_calls = 0;
    zb_vocoder_float_p(&v, &u, dur, 5, 1, f0, lsf, gain, NULL, pcm, 24);
    fail_calloc_at = 0;
    return 0;
}

static int test_iexcitation_oom(void)
{
    ZbVoice v;
    ZbUtt u;
    ZbPhone ph;
    int phfr[1] = {1}, blk[1] = {1};
    int32_t f0[1] = {0}, lsf[24], gain[1] = {0};
    short pcm[80];
    for (int i = 0; i < 24; i++) lsf[i] = 0x400 + i * 0x200;
    memset(&v, 0, sizeof v);
    memset(&u, 0, sizeof u);
    memset(&ph, 0, sizeof ph);
    v.rate = 16000; v.shift = 80;
    v.cfg.rate_adj = 100; v.cfg.sps_volume_adj = 100;
    v.cfg.sh_iters = 0; v.cfg.sh_intervals = 0;
    zb_vocoder_init(&v);
    ph.c.volume = 100;
    u.nphone = 1; u.ph = &ph;
    memset(pcm, 0x55, sizeof pcm);
    fail_calloc_at = 1; calloc_calls = 0;
    zb_vocoder_int_chunk(&v, &u, phfr, blk, 1, 1, 1, f0, lsf, gain, 0, 1, pcm);
    fail_calloc_at = 0;
    return 0;
}

static int test_wave_oom(void)
{
    ZbVoice v;
    ZbUtt u;
    ZbPhone ph;
    int dur[1] = {1};
    short pcm[80];
    short *out = NULL;
    long n = 0;
    ZbWaveRun *r;
    int ret;
    memset(&v, 0, sizeof v);
    memset(&u, 0, sizeof u);
    memset(&ph, 0, sizeof ph);
    memset(pcm, 0, sizeof pcm);
    v.rate = 16000; v.shift = 80;
    v.cfg.wavescale_sonic = 1;
    v.cfg.rate_adj = 100; v.cfg.sps_volume_adj = 100;
    ph.c.volume = 100;
    u.nphone = 1; u.ph = &ph;
    r = zb_wave_begin(&v, &u, NULL, dur, 1, NULL, NULL, 0);
    if (!r) return 1;
    fail_realloc_at = 1; realloc_calls = 0;
    ret = zb_wave_next(r, pcm, &out, &n);
    fail_realloc_at = 0;
    zb_wave_end(r);
    zb_wave_free(&v);
    if (ret != 1 || n >= 0 || out != NULL) {
        fprintf(stderr, "wave OOM not reported: ret=%d n=%ld out=%p\n", ret, n, (void *)out);
        return 1;
    }
    return 0;
}

int main(void)
{
    int bad = 0;
    bad |= test_sonic_oom();
    bad |= test_excitation_oom();
    bad |= test_iexcitation_oom();
    bad |= test_wave_oom();
    if (bad) { fprintf(stderr, "onecore_audit_oom_test: FAILED\n"); return 1; }
    printf("onecore_audit_oom_test: ok\n");
    return 0;
}
