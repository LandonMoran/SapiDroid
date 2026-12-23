/* zb_vocoder.c - CSpsVocoder float path (David): prepare (edge copy, LsfSharpen, LSF repair), excitation
 * (CExcitationGeneratorImpl<float>), LSF->LPC + all-pole synthesis (CLsfSynthesizerImpl<float,float>), silence
 * zeroing, volume. Transcribed from notes/backend_vocoder.md and tools/vocoder_model.py (verified bit-exact).
 * The engine processes an utterance in blocks of phones; all vocoder state (pulse position, FIR history,
 * filter memory, rand) is continuous across blocks, so one block per utterance gives identical samples. */
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "zb_internal.h"

/* Exact-order specialisations, on by default (1 = on, 0 = off). */
#ifndef ZB_POLE_24
#define ZB_POLE_24 1
#endif
#ifndef ZB_SOFTCLIP_FAST
#define ZB_SOFTCLIP_FAST 1
#endif
#include "zb_voctab.h"
#if defined(__aarch64__) && defined(__ARM_NEON)
#include <arm_neon.h>
#endif
#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__))
#include <immintrin.h>
#define ZB_HAVE_AVX2 1
#endif
#if defined(__SSE2__) && (defined(__x86_64__) || defined(__i386__))
#include <emmintrin.h>
#define ZB_SSE2 1
#endif

static const double ZB_PI = 3.141592653589793;

/* FUN_18000b1f0: "valid" FIR, products in float accumulated in double, first taps-1 outputs 0 */
static void fir_valid(const float *restrict h, const float *restrict x, float *restrict out, int n)
{
    int i, k;
    for (i = 0; i < 40 && i < n; i++) out[i] = 0.0f;
    for (i = 40; i < n; i++) {
        double acc = 0.0;
        for (k = 0; k < 41; k++) acc = acc + (double)(x[i - k] * h[k]);
        out[i] = (float)acc;
    }
}

/* silence zeroing (FUN_180009b14 / FUN_180074968): silence phones are zeroed from state s0 to s1 inclusive; with
 * SilenceNoiseSuppress = 0 an inner pause keeps its first and last two states (s0 = s1 = 2), an edge silence is zeroed
 * up to the neighbouring silence/utterance edge */
/* Silence zeroing (FUN_180009b14 / FUN_180074968) for phones [ph0, ph0+nph); pcm offset 0 is the first
 * sample of ph0.  Synthesis blocks are phone-aligned, so zeroing block by block covers exactly the ranges
 * one whole-buffer pass would. */
void zb_silence_zero_range(const ZbVoice *v, const ZbUtt *u, const int *dur, int nstate, int ph0, int nph,
                           short *pcm)
{
    const int shift = v->shift;
    int ph, off = 0;
    for (ph = ph0; ph < ph0 + nph; ph++) {
        const int *d = dur + ph * nstate;
        int s, tot = 0;
        for (s = 0; s < nstate; s++) tot += d[s];
        if (u->ph[ph].c.is_sil) {
            int s0 = nstate / 2, s1 = nstate / 2, a = 0, b = 0;
            if (v->cfg.silence_noise_suppress) { s0 = 0; s1 = nstate - 1; }
            else {
                if (ph == 0 || u->ph[ph - 1].c.is_sil) s0 = 0;
                if (ph + 1 >= u->nphone || u->ph[ph + 1].c.is_sil) s1 = nstate - 1;
            }
            for (s = 0; s < s0; s++) a += d[s];
            for (s = s0; s <= s1; s++) b += d[s];
            memset(pcm + (size_t)(off + a) * shift, 0, sizeof(short) * (size_t)b * shift);
        }
        off += tot;
    }
}

void zb_silence_zero(const ZbVoice *v, const ZbUtt *u, const int *dur, int nstate, short *pcm)
{
    zb_silence_zero_range(v, u, dur, nstate, 0, u->nphone, pcm);
}

void zb_vocoder_init(ZbVoice *v)
{
    const double *w = v->rate == 16000 ? zb_band_w16k : zb_band_w8k;
    int k, b;
    float e = 0.0f, a;
    for (k = 0; k < 41; k++) {
        double dv = 0.0, du = 0.0;
        for (b = 0; b < 5; b++) {
            dv = dv + w[b] * zb_band41[b][k];
            du = du + (1.0 - w[b]) * zb_band41[b][k];
        }
        v->hv[k] = (float)dv;
        v->hu[k] = (float)du;
    }
    for (k = 0; k < 1024; k++) memcpy(&v->noise[k], &zb_noise1024[k], 4);
    for (k = 0; k < 1024; k++) e = e + v->noise[k] * v->noise[k];
    a = 1024.0f / e;
    v->g40 = (float)sqrt((double)(a / 40.0f));
    v->g80 = (float)sqrt((double)(a / 80.0f));
    fir_valid(v->hu, v->noise, v->noise_uv, 1024);
    zb_vocoder_int_init(v);
}

/* ---------------------------------------------------------------- LsfSharpen (FUN_180012408, multi-interval) */
static const float mingap_base[4] = {0.28f, 0.7f, 1.2f, 1.8f};

static void sharpen_pass(float *x, int p, int d, float step, float low, float high)
{
    float acc[64], out[64];
    int i, j, k;
    memset(acc, 0, sizeof(float) * p);
    for (i = d; i < p - d; i++) {
        float f = x[i], w, fl, fr, c = 0.0f, delta;
        if (f <= low) w = ((f - 0.0f) * step) / (low - 0.0f);
        else {
            w = step;
            if (high <= f) w = step - ((f - high) * step) / (0.5f - high);
        }
        fl = f - x[i - d];
        fr = x[i + d] - f;
        if (fl != 0.0f) {
            float den = (fr * fr) / fl + fl;
            if (den != 0.0f) c = (w * fr) / den;
        }
        delta = (fl - fr) * c;
        acc[i] = delta + acc[i];
        for (j = 1; j < d; j++) {
            float t = 0.0f;
            if (fl != 0.0f) acc[i - j] = ((f - x[i - j]) * delta) / fl + acc[i - j];
            else acc[i - j] = acc[i - j] + 0.0f;
            if (fr != 0.0f) t = ((x[i + j] - f) * delta) / fr;
            acc[i + j] = t + acc[i + j];
        }
    }
    for (k = 1; k < p - 1; k++) {
        int den = k;
        if (p - 1 - k < den) den = p - 1 - k;
        if (2 * d - 1 < den) den = 2 * d - 1;
        out[k] = acc[k] / (float)den + x[k];
    }
    for (k = 1; k < p - 1; k++) x[k] = out[k];
}

static void lsf_sharpen(const ZbConfig *c, float *x, int p)
{
    int it, intervals = c->sh_intervals, d, dd;
    int iters = c->sh_iters;
    if (intervals < 0) intervals = 0;
    if (intervals > 5) intervals = 5;
    if (iters < 0) iters = 0;
    if (iters > 64) iters = 64;
    d = intervals;
    for (it = 0; it < iters; it++) {
        if (d == 0) d = 1;
        sharpen_pass(x, p, d, c->sh_step, c->sh_low, c->sh_high);
        d--;
    }
    for (dd = intervals; dd - 1 > 0; dd--) {
        int i;
        float g;
        d = dd - 1;
        g = (mingap_base[dd - 2] * 0.5f) / (float)p;
        for (i = 0; i < p - d; i++) {
            float gap = x[i + d] - x[i];
            if (gap < g) {
                float adj = (g - gap) * 0.5f;
                x[i + d] = x[i + d] + adj;
                x[i] = x[i] - adj;
            }
        }
    }
}

/* ---------------------------------------------------------------- LSF repair (FUN_18006bfec) */
static void linfill(float *x, unsigned n, float a, float b)
{
    unsigned i;
    for (i = 0; i < n; i++) x[i] = (float)(i + 1) * ((b - a) / (float)(n + 1)) + a;
}
static void lsf_respace(float *x, unsigned n)  /* FUN_18006c18c */
{
    unsigned i = 0;
    float hi = 0.5f;
    while (i < n && !(0.0f < x[i] && x[i] < 0.5f)) i++;
    if (i != 0) linfill(x, i, 0.0f, i < n ? x[i] : 0.5f);
    if (i < n) {
        for (; i < n; i++) {
            if (x[i] <= 0.0f) break;
            if (hi <= x[i]) break;
        }
        if (i < n) linfill(x + i, n - i, x[(int)i - 1], hi);
    }
}
/* rows in order; have_prev = the row before this slice exists and is already repaired (a slice that
 * starts inside an utterance rather than at its first frame) */
static void repair_rows(float *lsf, int rows, int p, int have_prev)
{
    int r, k;
    for (r = 0; r < rows; r++) {
        float *x = lsf + (size_t)r * p;
        int sorted = 1, bad = 0;
        for (k = 1; k < p; k++)
            if (x[k] <= x[k - 1] && x[k - 1] != x[k]) { sorted = 0; break; }
        if (!sorted) {  /* FUN_18006c12c bubble sort */
            int swapped;
            do {
                swapped = 0;
                for (k = 1; k < p; k++)
                    if (x[k] < x[k - 1]) { float t = x[k - 1]; x[k - 1] = x[k]; x[k] = t; swapped = 1; }
            } while (swapped);
        }
        for (k = 0; k < p; k++)
            if (x[k] < 0.0f || 0.5f < x[k]) { bad = 1; break; }
        if (bad) {
            if (have_prev || r) memcpy(x, x - p, sizeof(float) * p);
            else lsf_respace(x, (unsigned)p);
        }
    }
}
void zb_lsf_repair(float *lsf, int rows, int p)
{
    repair_rows(lsf, rows, p, 0);
}

/* ---------------------------------------------------------------- excitation */
typedef struct {
    int last;
    float prevf0;
    int hist_valid;
    unsigned char hist[41];     /* pulse marks of the last 41 samples of the previous block */
} ZbExcState;

static void excitation(ZbVoice *v, ZbExcState *st, const float *f0, int nfr, int n, int shift, float *out)
{
    unsigned char *mark = (unsigned char *)calloc((size_t)n + 1, 1);
    int i, s = 0, m, k;
    float g = shift == 40 ? v->g40 : v->g80;
    if (!mark) { memset(out, 0, sizeof(float) * (size_t)(n > 0 ? n : 1)); return; }
    /* pulse train FUN_18002ce50 */
    for (i = 0; i < nfr && s < n; i++, s += shift) {
        float f = f0[i];
        if (f <= 3.0f) f = 0.0f;
        else {
            int T;
            if (st->prevf0 <= 3.0f) { mark[s] = 1; st->last = s; }
            T = (int)((float)v->rate / f);
            if (T) {
                for (m = s; m < s + shift; m++) {
                    unsigned kk = (unsigned)(m - st->last) / (unsigned)T, q;
                    if (kk >= 1) {
                        int step = T, base = st->last;
                        for (q = 0; q < kk; q++) {
                            int pos = step + base;
                            if (pos < 0) mark[0] = 1;
                            else if (pos < n) mark[pos] = 1;
                            step += T;
                            st->last = m;
                            base = m;
                        }
                    }
                }
            }
        }
        st->prevf0 = f;
    }
    st->last -= n;
    /* voiced FIR FUN_1800090e0: tails of the previous block's last 41 marks, then this block's marks */
    for (i = 0; i < n; i++) out[i] = 0.0f;
    if (st->hist_valid)
        for (i = 0; i < 41; i++)
            if (st->hist[i])
                for (k = 0; k < 41; k++)
                    if (i + k >= 41 && i + k - 41 < n) out[i + k - 41] = v->hv[k] + out[i + k - 41];
    for (m = 0; m < n; m++)
        if (mark[m])
            for (k = 0; k < 41 && m + k < n; k++) out[m + k] = v->hv[k] + out[m + k];
    {
        unsigned char h[41];
        for (k = 0; k < 41; k++) {
            int src = n - 41 + k;
            h[k] = (unsigned char)(src >= 0 ? mark[src] != 0 : st->hist[src + 41]);
        }
        memcpy(st->hist, h, 41);
        st->hist_valid = 1;
    }
    /* noise FUN_18000adc0 */
    for (i = 0; i < nfr && (i + 1) * shift <= n; i++) {
        int r = zb_rand(v), off = shift + r % (1024 - 2 * shift);
        float *o = out + i * shift;
        if (f0[i] > 3.0f) {
#if defined(ZB_SSE2)
            int kk = 0;
            const __m128 gv = _mm_set1_ps(g);
            for (; kk + 3 < shift; kk += 4) {
                __m128 nv = _mm_loadu_ps(v->noise_uv + off + kk);
                __m128 ov = _mm_loadu_ps(o + kk);
                _mm_storeu_ps(o + kk, _mm_add_ps(_mm_mul_ps(nv, gv), ov));
            }
            for (; kk < shift; kk++) o[kk] = v->noise_uv[off + kk] * g + o[kk];
#elif defined(__aarch64__) && defined(__ARM_NEON)
            int kk = 0;
            const float32x4_t gv = vdupq_n_f32(g);
            for (; kk + 3 < shift; kk += 4) {
                float32x4_t nv = vld1q_f32(v->noise_uv + off + kk);
                float32x4_t ov = vld1q_f32(o + kk);
                vst1q_f32(o + kk, vaddq_f32(vmulq_f32(nv, gv), ov));
            }
            for (; kk < shift; kk++) o[kk] = v->noise_uv[off + kk] * g + o[kk];
#else
            for (k = 0; k < shift; k++) o[k] = v->noise_uv[off + k] * g + o[k];
#endif
        } else {
#if defined(ZB_SSE2)
            int kk = 0;
            const __m128 gv = _mm_set1_ps(g);
            for (; kk + 3 < shift; kk += 4)
                _mm_storeu_ps(o + kk, _mm_mul_ps(gv, _mm_loadu_ps(v->noise + off + kk)));
            for (; kk < shift; kk++) o[kk] = g * v->noise[off + kk];
#elif defined(__aarch64__) && defined(__ARM_NEON)
            int kk = 0;
            const float32x4_t gv = vdupq_n_f32(g);
            for (; kk + 3 < shift; kk += 4)
                vst1q_f32(o + kk, vmulq_f32(gv, vld1q_f32(v->noise + off + kk)));
            for (; kk < shift; kk++) o[kk] = g * v->noise[off + kk];
#else
            for (k = 0; k < shift; k++) o[k] = g * v->noise[off + k];
#endif
        }
    }
    free(mark);
}

/* ---------------------------------------------------------------- LSP -> LPC (FUN_180014640) */
static void lsp2lpc_scalar(const float *c, int p, float *a)
{
    double P[34], Q[34], P2[34], Q2[34];
    int n = p / 2, i, j;
    P[0] = 1.0; P[1] = (double)(c[0] * -2.0f);
    Q[0] = 1.0; Q[1] = (double)(c[1] * -2.0f);
    for (i = 1; i < n; i++) {
        double d = (double)(c[2 * i] * -2.0f), e = (double)(c[2 * i + 1] * -2.0f);
        P2[0] = 1.0; Q2[0] = 1.0;
        P2[i + 1] = d * P[i] + (P[i - 1] + P[i - 1]);
        Q2[i + 1] = e * Q[i] + (Q[i - 1] + Q[i - 1]);
        for (j = i; j > 1; j--) {
            P2[j] = d * P[j - 1] + P[j] + P[j - 2];
            Q2[j] = e * Q[j - 1] + Q[j] + Q[j - 2];
        }
        P2[1] = d * P[0] + P[1];
        Q2[1] = e * Q[0] + Q[1];
        for (j = 0; j <= i + 1; j++) { P[j] = P2[j]; Q[j] = Q2[j]; }
    }
    j = 1;
    while (j <= n - 1) {
        int jj;
        for (jj = j; jj <= j + 1; jj++) {
            double sp = P[jj] + P[jj - 1], dq = Q[jj] - Q[jj - 1];
            a[jj - 1] = (float)((dq + sp) * 0.5);
            a[p - jj] = (float)((sp - dq) * 0.5);
        }
        j += 2;
    }
    if (j <= n) {
        double dq = Q[j] - Q[j - 1];
        a[j - 1] = (float)(((dq + P[j]) + P[j - 1]) * 0.5);
        a[p - j] = (float)(((P[j] + P[j - 1]) - dq) * 0.5);
    }
}

#if defined(ZB_HAVE_AVX2)
static int zb_have_avx2(void) {
    static int v = -1;
    if (v < 0) v = __builtin_cpu_supports("avx2") ? 1 : 0;
    return v;
}
__attribute__((target("avx2")))
static void lsp2lpc_avx2(const float *c, int p, float *a) {
    double A[34], B[34], C[34], D[34];
    double *P = A, *Q = C, *P2 = B, *Q2 = D, *t;
    int n = p / 2, i, j;
    P[0] = 1.0; P[1] = (double)(c[0] * -2.0f);
    Q[0] = 1.0; Q[1] = (double)(c[1] * -2.0f);
    for (i = 1; i < n; i++) {
        double d = (double)(c[2 * i] * -2.0f), e = (double)(c[2 * i + 1] * -2.0f);
        P2[0] = 1.0; Q2[0] = 1.0;
        P2[i + 1] = d * P[i] + (P[i - 1] + P[i - 1]);
        Q2[i + 1] = e * Q[i] + (Q[i - 1] + Q[i - 1]);
        __m256d vd = _mm256_set1_pd(d), ve = _mm256_set1_pd(e);
        for (j = 2; j + 3 <= i; j += 4) {
            __m256d p1 = _mm256_mul_pd(vd, _mm256_loadu_pd(P + j - 1));
            __m256d p = _mm256_add_pd(p1, _mm256_loadu_pd(P + j));
            p = _mm256_add_pd(p, _mm256_loadu_pd(P + j - 2));
            _mm256_storeu_pd(P2 + j, p);
            __m256d q1 = _mm256_mul_pd(ve, _mm256_loadu_pd(Q + j - 1));
            __m256d q = _mm256_add_pd(q1, _mm256_loadu_pd(Q + j));
            q = _mm256_add_pd(q, _mm256_loadu_pd(Q + j - 2));
            _mm256_storeu_pd(Q2 + j, q);
        }
        for (; j <= i; j++) {
            P2[j] = (d * P[j - 1] + P[j]) + P[j - 2];
            Q2[j] = (e * Q[j - 1] + Q[j]) + Q[j - 2];
        }
        P2[1] = d * P[0] + P[1];
        Q2[1] = e * Q[0] + Q[1];
        t = P; P = P2; P2 = t;
        t = Q; Q = Q2; Q2 = t;
    }
    j = 1;
    while (j <= n - 1) {
        int jj;
        for (jj = j; jj <= j + 1; jj++) {
            double sp = P[jj] + P[jj - 1], dq = Q[jj] - Q[jj - 1];
            a[jj - 1] = (float)((dq + sp) * 0.5);
            a[p - jj] = (float)((sp - dq) * 0.5);
        }
        j += 2;
    }
    if (j <= n) {
        double dq = Q[j] - Q[j - 1];
        a[j - 1] = (float)(((dq + P[j]) + P[j - 1]) * 0.5);
        a[p - j] = (float)(((P[j] + P[j - 1]) - dq) * 0.5);
    }
}
#endif

#if defined(__aarch64__) && defined(__ARM_NEON)
/* Same per-element double operations and order as lsp2lpc_scalar/avx2, two recurrence taps per vector. */
static void lsp2lpc_neon(const float *c, int p, float *a) {
    double A[34], B[34], C[34], D[34];
    double *P = A, *Q = C, *P2 = B, *Q2 = D, *t;
    int n = p / 2, i, j;
    P[0] = 1.0; P[1] = (double)(c[0] * -2.0f);
    Q[0] = 1.0; Q[1] = (double)(c[1] * -2.0f);
    for (i = 1; i < n; i++) {
        double d = (double)(c[2 * i] * -2.0f), e = (double)(c[2 * i + 1] * -2.0f);
        P2[0] = 1.0; Q2[0] = 1.0;
        P2[i + 1] = d * P[i] + (P[i - 1] + P[i - 1]);
        Q2[i + 1] = e * Q[i] + (Q[i - 1] + Q[i - 1]);
        float64x2_t vd = vdupq_n_f64(d), ve = vdupq_n_f64(e);
        for (j = 2; j + 1 <= i; j += 2) {
            float64x2_t p1 = vmulq_f64(vd, vld1q_f64(P + j - 1));
            float64x2_t p = vaddq_f64(p1, vld1q_f64(P + j));
            p = vaddq_f64(p, vld1q_f64(P + j - 2));
            vst1q_f64(P2 + j, p);
            float64x2_t q1 = vmulq_f64(ve, vld1q_f64(Q + j - 1));
            float64x2_t q = vaddq_f64(q1, vld1q_f64(Q + j));
            q = vaddq_f64(q, vld1q_f64(Q + j - 2));
            vst1q_f64(Q2 + j, q);
        }
        for (; j <= i; j++) {
            P2[j] = (d * P[j - 1] + P[j]) + P[j - 2];
            Q2[j] = (e * Q[j - 1] + Q[j]) + Q[j - 2];
        }
        P2[1] = d * P[0] + P[1];
        Q2[1] = e * Q[0] + Q[1];
        t = P; P = P2; P2 = t;
        t = Q; Q = Q2; Q2 = t;
    }
    j = 1;
    while (j <= n - 1) {
        int jj;
        for (jj = j; jj <= j + 1; jj++) {
            double sp = P[jj] + P[jj - 1], dq = Q[jj] - Q[jj - 1];
            a[jj - 1] = (float)((dq + sp) * 0.5);
            a[p - jj] = (float)((sp - dq) * 0.5);
        }
        j += 2;
    }
    if (j <= n) {
        double dq = Q[j] - Q[j - 1];
        a[j - 1] = (float)(((dq + P[j]) + P[j - 1]) * 0.5);
        a[p - j] = (float)(((P[j] + P[j - 1]) - dq) * 0.5);
    }
}
#endif

static void lsp2lpc(const float *c, int p, float *a) {
#if defined(ZB_HAVE_AVX2)
    if (zb_have_avx2()) { lsp2lpc_avx2(c, p, a); return; }
#elif defined(__aarch64__) && defined(__ARM_NEON)
    lsp2lpc_neon(c, p, a); return;
#endif
    lsp2lpc_scalar(c, p, a);
}

static short softclip(float y)
{
#if ZB_SOFTCLIP_FAST
    if (y <= 31000.0f && y >= -31000.0f) return (short)(int)y;
#endif
    double x = fabs((double)y);
    if (x > 31000.0) {
        float r = (float)(32767.0 - exp((x - 31000.0) * -1.0 * 0.0005000000237487257) * 1767.0);
        if (!(y > 0.0f)) r = r * -1.0f;
        return (short)(int)r;
    }
    return (short)(int)y;
}

/* FUN_18006b620 without spectrum warp / power normalisation; hist[p] = filter memory */
static void synth(const float *lsf, int p, const float *gain, const float *exc, int nfr, int shift, float *hist, short *out)
{
    float Bbuf[192];
    float *B = (p + shift <= 192) ? Bbuf : (float *)malloc(sizeof(float) * (size_t)(p + shift));
    float c[64], a[64];
    if (!B) return;
    int u, n, k;
    memcpy(B, hist, sizeof(float) * p);
    for (u = 0; u < nfr; u++) {
        float gv = gain[u], g = gv != 0.0f ? (float)exp((double)gv) : 0.0f;
        int tries = 0;
        for (k = 0; k < p; k++) {
            double x = (double)lsf[u * p + k];
            c[k] = (float)cos(x * ZB_PI + x * ZB_PI);
        }
        lsp2lpc(c, p, a);
        for (;;) {
            int bad = 0;
            tries++;
#if ZB_POLE_24
            if (p == 24) {
                for (n = 0; n < shift; n++) {
                    float acc = g * exc[u * shift + n];
                    const float *bp = B + n;
                    acc = acc - bp[23] * a[0]; acc = acc - bp[22] * a[1];
                    acc = acc - bp[21] * a[2]; acc = acc - bp[20] * a[3];
                    acc = acc - bp[19] * a[4]; acc = acc - bp[18] * a[5];
                    acc = acc - bp[17] * a[6]; acc = acc - bp[16] * a[7];
                    acc = acc - bp[15] * a[8]; acc = acc - bp[14] * a[9];
                    acc = acc - bp[13] * a[10]; acc = acc - bp[12] * a[11];
                    acc = acc - bp[11] * a[12]; acc = acc - bp[10] * a[13];
                    acc = acc - bp[9] * a[14]; acc = acc - bp[8] * a[15];
                    acc = acc - bp[7] * a[16]; acc = acc - bp[6] * a[17];
                    acc = acc - bp[5] * a[18]; acc = acc - bp[4] * a[19];
                    acc = acc - bp[3] * a[20]; acc = acc - bp[2] * a[21];
                    acc = acc - bp[1] * a[22]; acc = acc - bp[0] * a[23];
                    B[n + 24] = acc;
                    if (tries < 5 && (acc > 31000.0f || acc < -31000.0f)) { bad = 1; break; }
                    out[u * shift + n] = softclip(acc);
                }
            } else
#endif
            for (n = 0; n < shift; n++) {
                float acc = g * exc[u * shift + n];
                for (k = 0; k < p; k++) acc = acc - B[n + p - 1 - k] * a[k];
                B[n + p] = acc;
                if (tries < 5 && (acc > 31000.0f || acc < -31000.0f)) { bad = 1; break; }
                out[u * shift + n] = softclip(acc);
            }
            if (!bad) break;
            {
                float fac = 0.99f, mm = 0.99f;
                for (k = 0; k < p; k++) { a[k] = fac * a[k]; fac = fac * mm; }
            }
        }
        memmove(B, B + shift, sizeof(float) * p);
    }
    memcpy(hist, B, sizeof(float) * p);
    if (B != Bbuf) free(B);
}

/* FUN_18002c420 */
void zb_scale_pcm(short *s, long n, float g)
{
    long i;
    for (i = 0; i < n; i++) {
        float x = (float)(int)s[i] * g, y = -31000.0f;
        if (-31000.0f <= x) y = x;
        if (31000.0f <= y) y = 31000.0f;
        s[i] = (short)(int)y;
    }
}

/* FUN_1801487ec: SAPI volume curve (-25 dB range) */
float zb_sapi_vol_gain(float x)
{
    if (0.1f <= x) return (float)pow(10.0, (double)((1.0f - x) * -25.0f) / 20.0);
    return (x / 0.1f) * (float)pow(10.0, (double)((1.0f - 0.1f) * -25.0f) / 20.0);
}

/* FUN_180009b14 / FUN_180074968 block grouping inside one vocoder chunk (phones [ph0, ph0+nph)): consecutive phones
 * with the same waveform-stretch flag and XML rate, at most cap frames (the longest phone of the utterance = output
 * buffer), and the first block of a chunk holds at most 2 phones. blk[] receives the phone counts; returns #blocks. */
int zb_split_blocks(const ZbUtt *u, const int *phfr, int ph0, int nph, const int *stretch, int cap, int *blk)
{
    int i = ph0, end = ph0 + nph, nb = 0, first = 1;
    while (i < end) {
        int count = 0, frames = 0, flag = stretch ? stretch[i] : 0, xr = u->ph[i].c.rate;
        for (;;) {
            if (frames + phfr[i] > cap && count) break;
            frames += phfr[i];
            count++;
            i++;
            if (i >= end) break;
            if ((stretch ? stretch[i] : 0) != flag || u->ph[i].c.rate != xr) break;
            if (first && count > 1) break;
        }
        blk[nb++] = count;
        first = 0;
    }
    return nb;
}

/* ---------------------------------------------------------------- one synthesis block at a time */
/* The engine vocodes in blocks of phones and only the state inside the run (pulse position, FIR history,
 * filter memory) has to span them, so a block's samples do not depend on a later block existing.  The
 * prepare steps are per row and are done for a block's rows just before it, which leaves every sample
 * identical to one whole-utterance pass. */
struct ZbVocRun {
    ZbVoice *v;
    const ZbUtt *u;
    const int *dur;
    int nstate, T, shift, p;
    const float *f0;
    float *lsf;
    const float *gain;
    const int *stretch;
    short *pcm;
    const float *mbe;
    int nbands;
    float *exc, hist[64];
    ZbExcState st;
    int *phfr, *blk, nb, b, ph, f, cap;
};

static void excitation_mbe(ZbVoice *v, ZbExcState *st, const float *f0, const float *mbe, int nb, int nfr, int n, int shift,
                           float *out);

ZbVocRun *zb_voc_begin(ZbVoice *v, const ZbUtt *u, const int *dur, int nstate, int T, const float *f0, float *lsf,
                       const float *gain, const int *stretch, short *pcm)
{
    return zb_voc_begin_mbe(v, u, dur, nstate, T, f0, lsf, gain, stretch, pcm, 24, NULL, 0);
}

ZbVocRun *zb_voc_begin_mbe(ZbVoice *v, const ZbUtt *u, const int *dur, int nstate, int T, const float *f0, float *lsf,
                           const float *gain, const int *stretch, short *pcm, int p, const float *mbe, int nbands)
{
    ZbVocRun *r = (ZbVocRun *)calloc(1, sizeof *r);
    int ph, s, row;
    if (!r) return NULL;
    r->v = v; r->u = u; r->dur = dur; r->nstate = nstate; r->T = T; r->shift = v->shift; r->p = p;
    r->f0 = f0; r->lsf = lsf; r->gain = gain; r->stretch = stretch; r->pcm = pcm;
    r->mbe = mbe; r->nbands = nbands;
    /* prepare FUN_18010ca5c: whole utterance in one chunk: head = tail = 10 */
    if (20 < T) {
        for (row = 0; row < 10; row++) memcpy(lsf + row * r->p, lsf + 10 * r->p, sizeof(float) * r->p);
        for (row = T - 10; row < T; row++) memcpy(lsf + row * r->p, lsf + (T - 11) * r->p, sizeof(float) * r->p);
    } else {
        memset(lsf, 0, sizeof(float) * (size_t)T * r->p);
        memset((float *)gain, 0, sizeof(float) * (size_t)T);
    }
    r->exc = (float *)malloc(sizeof(float) * (size_t)(T > 0 ? (long)T * r->shift : 1));
    memset(&r->st, 0, sizeof r->st);
    memset(r->hist, 0, sizeof r->hist);
    r->phfr = (int *)calloc((size_t)u->nphone + 1, sizeof(int));
    r->blk = (int *)calloc((size_t)u->nphone + 1, sizeof(int));
    if (!r->exc || !r->phfr || !r->blk) { zb_voc_end(r); return NULL; }
    for (ph = 0; ph < u->nphone; ph++) {
        for (s = 0; s < nstate; s++) r->phfr[ph] += dur[ph * nstate + s];
        if (r->cap < r->phfr[ph]) r->cap = r->phfr[ph];
    }
    r->nb = zb_split_blocks(u, r->phfr, 0, u->nphone, stretch, r->cap, r->blk);
    return r;
}

/* Vocode the next block.  Returns 0 at the end, else 1 and the block's sample offset, sample count and
 * phone range. */
int zb_voc_next(ZbVocRun *r, long *off, int *n, int *phone0, int *phones)
{
    int nf = 0, k, row;
    if (!r || r->b >= r->nb) return 0;
    for (k = 0; k < r->blk[r->b]; k++) nf += r->phfr[r->ph + k];
    /* LsfSharpen and the repair are per row: a block's rows are ready when the block is */
    for (row = r->f; row < r->f + nf; row++) lsf_sharpen(&r->v->cfg, r->lsf + (size_t)row * r->p, r->p);
    repair_rows(r->lsf + (size_t)r->f * r->p, nf, r->p, r->f > 0);
    *off = (long)r->f * r->shift;
    *n = nf * r->shift;
    *phone0 = r->ph;
    *phones = r->blk[r->b];
    if (r->mbe) excitation_mbe(r->v, &r->st, r->f0 + r->f, r->mbe + (size_t)r->f * r->nbands, r->nbands, nf,
                               nf * r->shift, r->shift, r->exc + (size_t)r->f * r->shift);
    else excitation(r->v, &r->st, r->f0 + r->f, nf, nf * r->shift, r->shift, r->exc + (size_t)r->f * r->shift);
    synth(r->lsf + (size_t)r->f * r->p, r->p, r->gain + r->f, r->exc + (size_t)r->f * r->shift, nf, r->shift, r->hist,
          r->pcm + (size_t)r->f * r->shift);
    zb_silence_zero_range(r->v, r->u, r->dur, r->nstate, r->ph, r->blk[r->b], r->pcm + (size_t)r->f * r->shift);
    r->ph += r->blk[r->b];
    r->f += nf;
    r->b++;
    return 1;
}

void zb_voc_end(ZbVocRun *r)
{
    if (!r) return;
    free(r->exc);
    free(r->phfr);
    free(r->blk);
    free(r);
}

void zb_vocoder_float(ZbVoice *v, const ZbUtt *u, const int *dur, int nstate, int T, const float *f0, float *lsf, const float *gain,
                      const int *stretch, short *pcm)
{
    ZbVocRun *r = zb_voc_begin(v, u, dur, nstate, T, f0, lsf, gain, stretch, pcm);
    long off;
    int n, ph0, nph;
    if (!r) return;
    while (zb_voc_next(r, &off, &n, &ph0, &nph)) {
    }
    zb_voc_end(r);
}

/* per-phone SAPI volume (FUN_18006d71c), applied segment by segment */
void zb_apply_sapi_volume(const ZbUtt *u, const int *dur, int nstate, int shift, int sitevol, short *pcm)
{
    int ph, off = 0, s;
    for (ph = 0; ph < u->nphone; ph++) {
        int tot = 0;
        for (s = 0; s < nstate; s++) tot += dur[ph * nstate + s];
        if ((float)u->ph[ph].c.volume != 100.0f || sitevol != 100) {
            float x = (((float)sitevol * (float)u->ph[ph].c.volume) / 100.0f) / 100.0f;
            zb_scale_pcm(pcm + off * shift, (long)tot * shift, zb_sapi_vol_gain(x));
        }
        off += tot;
    }
}
/* ---------------------------------------------------------------- neural voices (Eva, Sarah, Matilda) */
/* The neural voices use the same vocoder at a larger LSF order (40 rather than 24), and Sarah's excitation has
 * five band strengths that the network predicts per frame; zb_vocoder_float() is the order-24, no-MBE case. */

/* tap weights of the five bands (zb_band41) for one frame's band strengths vb[0..4] in 0..1 */
static void mbe_taps(const float *vb, float *hv, float *hu)
{
    int k, b;
    for (k = 0; k < 41; k++) {
        double dv = 0.0, du = 0.0;
        for (b = 0; b < 5; b++) {
            double w = (double)vb[b];
            dv = dv + w * zb_band41[b][k];
            du = du + (1.0 - w) * zb_band41[b][k];
        }
        hv[k] = (float)dv;
        hu[k] = (float)du;
    }
}

/* excitation() with per-frame band strengths: the periodic part uses hv, the noise part hu */
static void excitation_mbe(ZbVoice *v, ZbExcState *st, const float *f0, const float *mbe, int nb, int nfr, int n, int shift,
                           float *out)
{
    unsigned char *mark = (unsigned char *)calloc((size_t)n + 1, 1);
    int i, s = 0, m, k;
    float g = shift == 40 ? v->g40 : shift == 80 ? v->g80 : 0.0f, hv[41], hu[41], vb[5];
    unsigned char prev[41];
    if (!mark) return;
    for (i = 0; i < nfr && s < n; i++, s += shift) {
        float f = f0[i];
        if (f <= 3.0f) f = 0.0f;
        else {
            int T;
            if (st->prevf0 <= 3.0f) { mark[s] = 1; st->last = s; }
            T = (int)((float)v->rate / f);
            if (T) {
                for (m = s; m < s + shift; m++) {
                    unsigned kk = (unsigned)(m - st->last) / (unsigned)T, q;
                    if (kk >= 1) {
                        int step = T, base = st->last;
                        for (q = 0; q < kk; q++) {
                            int pos = step + base;
                            if (pos < 0) mark[0] = 1;
                            else if (pos < n) mark[pos] = 1;
                            step += T;
                            st->last = m;
                            base = m;
                        }
                    }
                }
            }
        }
        st->prevf0 = f;
    }
    st->last -= n;
    for (k = 0; k < 41; k++) prev[k] = st->hist_valid ? st->hist[k] : 0;
    for (i = 0; (i + 1) * shift <= n; i++) {
        float *o = out + i * shift;
        const unsigned char *mk = mark + i * shift;
        int b;
        for (b = 0; b < 5; b++) vb[b] = (i < nfr && b < nb) ? mbe[(size_t)i * nb + b] : 0.0f;
        mbe_taps(vb, hv, hu);
        for (k = 0; k < shift; k++) o[k] = 0.0f;
        for (m = 0; m < 41; m++)
            if (prev[m])
                for (k = 0; k < 41; k++)
                    if (m + k >= 41 && m + k - 41 < shift) o[m + k - 41] = hv[k] + o[m + k - 41];
        for (m = 0; m < shift; m++)
            if (mk[m])
                for (k = 0; k < 41 && m + k < shift; k++) o[m + k] = hv[k] + o[m + k];
        for (k = 0; k < 41; k++) {
            int src = shift - 41 + k;
            prev[k] = (unsigned char)(src >= 0 ? mk[src] != 0 : prev[src + 41]);
        }
        {
            int r = zb_rand(v);
            if (i < nfr && f0[i] > 3.0f) {
                const float *x = v->noise + r % (1024 - (shift + 40));
                /* Keep the per-sample k order; the k loop outside lets the independent sample sums overlap. */
                double acc[shift];
                for (m = 0; m < shift; m++) acc[m] = 0.0;
#if defined(ZB_SSE2)
                for (m = 0; m + 1 < shift; m += 2) {
                    __m128d av = _mm_setzero_pd();
                    for (k = 0; k < 41; k++) {
                        __m128 xf = _mm_castsi128_ps(_mm_loadl_epi64((const __m128i *)(x + m + 40 - k)));
                        __m128 pf = _mm_mul_ps(xf, _mm_set1_ps(hu[k]));
                        av = _mm_add_pd(av, _mm_cvtps_pd(pf));
                    }
                    acc[m] = _mm_cvtsd_f64(av);
                    acc[m + 1] = _mm_cvtsd_f64(_mm_unpackhi_pd(av, av));
                }
                for (; m < shift; m++) {
                    for (k = 0; k < 41; k++) {
                        float prod = x[m + 40 - k] * hu[k];
                        acc[m] = acc[m] + (double)prod;
                    }
                }
                {
                    int mm = 0;
                    const __m128 gv = _mm_set1_ps(g);
                    for (; mm + 1 < shift; mm += 2) {
                        __m128d av = _mm_loadu_pd(acc + mm);
                        __m128 f = _mm_cvtpd_ps(av);
                        __m128 ov = _mm_castsi128_ps(_mm_loadl_epi64((const __m128i *)(o + mm)));
                        __m128 r = _mm_add_ps(_mm_mul_ps(gv, f), ov);
                        _mm_storel_epi64((__m128i *)(o + mm), _mm_castps_si128(r));
                    }
                    for (; mm < shift; mm++) o[mm] = g * (float)acc[mm] + o[mm];
                }
#elif defined(__aarch64__) && defined(__ARM_NEON)
                for (m = 0; m + 1 < shift; m += 2) {
                    float64x2_t av = vdupq_n_f64(0.0);
                    for (k = 0; k < 41; k++) {
                        float32x2_t xf = vld1_f32(x + m + 40 - k);
                        float32x2_t pf = vmul_f32(xf, vdup_n_f32(hu[k]));
                        av = vaddq_f64(av, vcvt_f64_f32(pf));
                    }
                    acc[m] = vgetq_lane_f64(av, 0);
                    acc[m + 1] = vgetq_lane_f64(av, 1);
                }
                for (; m < shift; m++) {
                    for (k = 0; k < 41; k++) {
                        float prod = x[m + 40 - k] * hu[k];
                        acc[m] = acc[m] + (double)prod;
                    }
                }
                {
                    int mm = 0;
                    const float32x2_t gv = vdup_n_f32(g);
                    for (; mm + 1 < shift; mm += 2) {
                        float64x2_t av = vld1q_f64(acc + mm);
                        float32x2_t f = vcvt_f32_f64(av);
                        float32x2_t ov = vld1_f32(o + mm);
                        vst1_f32(o + mm, vadd_f32(vmul_f32(gv, f), ov));
                    }
                    for (; mm < shift; mm++) o[mm] = g * (float)acc[mm] + o[mm];
                }
#else
                for (k = 0; k < 41; k++) {
                    float hk = hu[k];
                    for (m = 0; m < shift; m++) {
                        float prod = x[m + 40 - k] * hk;
                        acc[m] = acc[m] + (double)prod;
                    }
                }
                for (m = 0; m < shift; m++) o[m] = g * (float)acc[m] + o[m];
#endif
            } else {
                int off = r % (1024 - shift);
#if defined(ZB_SSE2)
                {
                    int mm = 0;
                    const __m128 gv = _mm_set1_ps(g);
                    for (; mm + 3 < shift; mm += 4)
                        _mm_storeu_ps(o + mm, _mm_mul_ps(gv, _mm_loadu_ps(v->noise + off + mm)));
                    for (; mm < shift; mm++) o[mm] = g * v->noise[off + mm];
                }
#elif defined(__aarch64__) && defined(__ARM_NEON)
                {
                    int mm = 0;
                    const float32x4_t gv = vdupq_n_f32(g);
                    for (; mm + 3 < shift; mm += 4)
                        vst1q_f32(o + mm, vmulq_f32(gv, vld1q_f32(v->noise + off + mm)));
                    for (; mm < shift; mm++) o[mm] = g * v->noise[off + mm];
                }
#else
                for (m = 0; m < shift; m++) o[m] = g * v->noise[off + m];
#endif
            }
        }
    }
    memcpy(st->hist, prev, 41);
    st->hist_valid = 1;
    free(mark);
}

void zb_vocoder_float_p(ZbVoice *v, const ZbUtt *u, const int *dur, int nstate, int T, const float *f0, float *lsf,
                        const float *gain, const int *stretch, short *pcm, int p)
{
    zb_vocoder_float_mbe(v, u, dur, nstate, T, f0, lsf, gain, stretch, pcm, p, NULL, 0);
}

void zb_vocoder_float_mbe(ZbVoice *v, const ZbUtt *u, const int *dur, int nstate, int T, const float *f0, float *lsf,
                          const float *gain, const int *stretch, short *pcm, int p, const float *mbe, int nbands)
{
    const ZbConfig *cfg = &v->cfg;
    const int shift = v->shift, n = T * shift;
    float *exc, hist[64];
    ZbExcState st;
    int r, *phfr, *blk, nb, b, ph, cap = 0, f = 0;
    if (T <= 0) return;
    /* prepare FUN_18010ca5c: whole utterance in one chunk: head = tail = 10 */
    if (20 < T) {
        for (r = 0; r < 10; r++) memcpy(lsf + r * p, lsf + 10 * p, sizeof(float) * p);
        for (r = T - 10; r < T; r++) memcpy(lsf + r * p, lsf + (T - 11) * p, sizeof(float) * p);
    } else {
        memset(lsf, 0, sizeof(float) * (size_t)T * p);
        memset((float *)gain, 0, sizeof(float) * (size_t)T);
    }
    for (r = 0; r < T; r++) lsf_sharpen(cfg, lsf + r * p, p);
    zb_lsf_repair(lsf, T, p);
    exc = (float *)malloc(sizeof(float) * (size_t)(n ? n : 1));
    memset(&st, 0, sizeof st);
    memset(hist, 0, sizeof hist);
    phfr = (int *)calloc((size_t)u->nphone + 1, sizeof(int));
    blk = (int *)calloc((size_t)u->nphone + 1, sizeof(int));
    if (!exc || !phfr || !blk) { free(exc); free(phfr); free(blk); return; }
    for (ph = 0; ph < u->nphone; ph++) {
        for (r = 0; r < nstate; r++) phfr[ph] += dur[ph * nstate + r];
        if (cap < phfr[ph]) cap = phfr[ph];
    }
    nb = zb_split_blocks(u, phfr, 0, u->nphone, stretch, cap, blk);
    for (b = 0, ph = 0; b < nb; b++) {
        int nf = 0, k;
        for (k = 0; k < blk[b]; k++) nf += phfr[ph + k];
        ph += blk[b];
        if (mbe) excitation_mbe(v, &st, f0 + f, mbe + (size_t)f * nbands, nbands, nf, nf * shift, shift, exc + (size_t)f * shift);
        else excitation(v, &st, f0 + f, nf, nf * shift, shift, exc + (size_t)f * shift);
        synth(lsf + (size_t)f * p, p, gain + f, exc + (size_t)f * shift, nf, shift, hist, pcm + (size_t)f * shift);
        f += nf;
    }
    free(phfr);
    free(blk);
    free(exc);
    zb_silence_zero_range(v, u, dur, nstate, 0, u->nphone, pcm);
}
