/* Regression test: the block-at-a-time float vocoder (zb_voc_begin_mbe / zb_voc_next, used for the
 * neural voices and the HMM fast path) must write exactly the same PCM as the one-call
 * zb_vocoder_float_mbe pass, including multi-band excitation, LSF order 40 and silence zeroing.
 * Build: cc -std=c99 -O2 -Iengine engine/tests/zb_voc_stream_host_test.c engine/zb_vocoder.c -lm
 */
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../zb_internal.h"

/* The test does not need the fixed-point vocoder tables. */
void zb_vocoder_int_init(ZbVoice *v) { (void)v; }

static void run_case(int p, int nbands)
{
    enum { NPH = 5, NS = 5 };
    const int D = p, NB = nbands;
    const int dur[NPH * NS] = {
        2, 3, 2, 3, 2,   /* silence at the start */
        4, 5, 5, 4, 3,
        2, 2, 2, 2, 2,   /* inner pause */
        5, 6, 5, 4, 3,
        3, 2, 2, 2, 2
    };
    int phfr[NPH], T = 0, t, d, r;
    ZbPhone ph[NPH];
    ZbUtt u;
    ZbVoice v;
    short *whole, *stream;
    float *f0, *lsf0, *lsf1, *lsf2, *gain0, *gain1, *gain2, *mbe = NULL;
    long off;
    int n, ph0, nph, blocks = 0;

    memset(&v, 0, sizeof v);
    v.rate = 16000;
    v.shift = 80;
    v.cfg.silence_noise_suppress = 0;
    zb_vocoder_init(&v);

    memset(ph, 0, sizeof ph);
    for (int i = 0; i < NPH; i++) {
        ph[i].c.is_sil = (i == 0 || i == 2);
        for (d = 0; d < NS; d++) phfr[i] += dur[i * NS + d];
        T += phfr[i];
    }
    memset(&u, 0, sizeof u);
    u.nphone = NPH;
    u.ph = ph;

    f0 = calloc((size_t)T, sizeof(float));
    lsf0 = calloc((size_t)T * (size_t)D, sizeof(float));
    lsf1 = calloc((size_t)T * (size_t)D, sizeof(float));
    lsf2 = calloc((size_t)T * (size_t)D, sizeof(float));
    gain0 = calloc((size_t)T, sizeof(float));
    gain1 = calloc((size_t)T, sizeof(float));
    gain2 = calloc((size_t)T, sizeof(float));
    whole = calloc((size_t)T * 80, sizeof(short));
    stream = calloc((size_t)T * 80, sizeof(short));
    assert(f0 && lsf0 && lsf1 && lsf2 && gain0 && gain1 && gain2 && whole && stream);
    if (NB > 0) {
        mbe = calloc((size_t)T * (size_t)NB, sizeof(float));
        assert(mbe);
    }
    for (t = 0; t < T; t++) {
        f0[t] = (t % 17 < 5) ? 0.0f : 120.0f + (float)(t % 9) * 11.0f;
        gain0[t] = 0.2f + 0.05f * (float)(t % 7);
        for (r = 0; r < D; r++) {
            float x = (float)(r + 1) / (float)(D + 1) * 0.46f;
            lsf0[(size_t)t * D + r] = x + 0.001f * (float)(t % 5) / (float)(r + 1);
        }
        if (NB > 0)
            for (r = 0; r < NB; r++)
                mbe[(size_t)t * NB + r] = 0.15f + 0.12f * (float)((t + r * 3) % 5);
    }
    memcpy(lsf1, lsf0, sizeof(float) * (size_t)T * (size_t)D);
    memcpy(lsf2, lsf0, sizeof(float) * (size_t)T * (size_t)D);
    memcpy(gain1, gain0, sizeof(float) * (size_t)T);
    memcpy(gain2, gain0, sizeof(float) * (size_t)T);

    zb_srand(&v, 0x406);
    zb_vocoder_float_mbe(&v, &u, dur, NS, T, f0, lsf1, gain1, NULL, whole, D, mbe, NB);

    zb_srand(&v, 0x406);
    ZbVocRun *vr = zb_voc_begin_mbe(&v, &u, dur, NS, T, f0, lsf2, gain2, NULL, stream, D, mbe, NB);
    assert(vr);
    while (zb_voc_next(vr, &off, &n, &ph0, &nph)) {
        blocks++;
        assert(off >= 0 && n > 0 && off + n <= (long)T * 80);
    }
    zb_voc_end(vr);

    assert(blocks > 1);   /* it really did run block by block */
    for (t = 0; t < T * 80; t++)
        if (whole[t] != stream[t]) {
            fprintf(stderr, "p=%d bands=%d: sample %d differs: %d vs %d\n", p, NB, t, whole[t], stream[t]);
            abort();
        }
    free(f0); free(lsf0); free(lsf1); free(lsf2); free(gain0); free(gain1); free(gain2);
    free(whole); free(stream); free(mbe);
}

int main(void)
{
    run_case(40, 5);   /* Sarah-like: order 40, multi-band excitation */
    run_case(40, 0);   /* Eva-like: order 40, plain excitation */
    run_case(24, 0);   /* Matilda/order-24 path */
    puts("zb_voc_stream_host_test: ok");
    return 0;
}
