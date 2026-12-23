/* zb_vocoder_int.c - CSpsVocoder fixed-point path (OneCore Zira / Mark): per LSF chunk prepare (FUN_18010c148: edge
 * copy FUN_1800a1db0, int LsfSharpen FUN_18003adb0, int LSF repair FUN_18006cc7c), CExcitationGeneratorImpl<int>
 * (FUN_18010e0d4: Q13 pulse FIR, Q13/Q14 noise), CLsfSynthesizerImpl<short,int> (FUN_18006c250: cos/exp tables, Q30
 * LSP->LPC with permuted pairs, int16 filter memory). Transcribed from tools/vocoder_model_int.py (verified bit-exact
 * against the engine) and the decompile. Excitation / filter state is continuous across chunks and reset per utterance. */
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include "zb_internal.h"
#if defined(__aarch64__) && defined(__ARM_NEON)
#include <arm_neon.h>
#endif
#if defined(__x86_64__) && (defined(__GNUC__) || defined(__clang__))
#include <immintrin.h>
#define ZBI_HAVE_AVX2 1
#endif
#include "zb_voctab_int.h"

void zb_ilsf_repair(int32_t *lsf, int rows, int p);

static short f2s(float x) { return (short)(int)x; }

/* called from zb_vocoder_init (after the float tables exist) */
void zb_vocoder_int_init(ZbVoice *v)
{
    int k;
    float e = 0.0f, a;
    int i1;
    for (k = 0; k < 41; k++) v->hv_i[k] = f2s(8192.0f * v->hv[k]);
    for (k = 0; k < 1024; k++) {
        v->noise_i[k] = f2s(8192.0f * v->noise[k]);
        v->noise_uv_i[k] = f2s(16384.0f * v->noise_uv[k]);
    }
    for (k = 0; k < 1024; k++) e = e + v->noise[k] * v->noise[k];
    a = 1024.0f / e;
    i1 = (int)((a * 16384.0f) * 16384.0f);
    v->g40_i = (short)(int)sqrt((double)(i1 / 40));
    v->g80_i = (short)(int)sqrt((double)(i1 / 80));
}

void zb_vocoder_int_reset(ZbVoice *v)
{
    v->iexc_last = 0;
    v->iexc_prevf0 = 0;
    v->ihist_valid = 0;
    memset(v->ihist, 0, sizeof v->ihist);
    memset(v->isyn_hist, 0, sizeof v->isyn_hist);
    zb_srand(v, 0x406);
}

/* int LsfSharpen (FUN_18003af48 / FUN_18003b084 / FUN_18003b2c0), MultipleInterval */
static void isharpen(const ZbConfig *c, int32_t *x, int p)
{
    const int st = f2s(c->sh_step * 32768.0f), lo = f2s(c->sh_low * 32768.0f), hi = f2s(c->sh_high * 32768.0f);
    static const float gapbase[4] = {0.28f, 0.7f, 1.2f, 1.8f};
    int d = c->sh_intervals, it, i, j, k, intervals = c->sh_intervals, iters = c->sh_iters;
    int acc[64], t[64];
    if (d < 0) d = 0;
    if (d > 5) d = 5;
    if (intervals < 0) intervals = 0;
    if (intervals > 5) intervals = 5;
    if (iters < 0) iters = 0;
    if (iters > 64) iters = 64;
    for (it = 0; it < iters; it++) {
        if (d == 0) d = 1;
        memset(acc, 0, sizeof(int) * p);
        for (i = d; i < p - d; i++) {
            int f = x[i], w, fl, fr, cc, delta;
            if (lo < f) {
                w = st;
                if (hi <= f) w = st - ((f - hi) * st) / (0x4000 - hi);
            } else
                w = (f * st) / lo;
            fl = f - x[i - d];
            fr = x[i + d] - f;
            if (fl == 0) cc = 0;
            else {
                int den = (fr * fr) / fl + fl;
                cc = den == 0 ? 0 : (w * fr) / den;
            }
            delta = ((fl - fr) * cc) / 0x8000;
            acc[i] += delta;
            for (j = 1; j < d; j++) {
                acc[i - j] += fl != 0 ? ((f - x[i - j]) * delta) / fl : 0;
                acc[i + j] += fr != 0 ? ((x[i + j] - f) * delta) / fr : 0;
            }
        }
        for (k = 1; k < p - 1; k++) {
            int den = k;
            if (p - 1 - k < den) den = p - 1 - k;
            if (2 * d - 1 < den) den = 2 * d - 1;
            t[k] = acc[k] / den + x[k];
        }
        for (k = 1; k < p - 1; k++) x[k] = t[k];
        d--;
    }
    for (d = intervals - 1; d > 0; d--) {
        int g = (int)(gapbase[d - 1] * 16384.0f) / p;
        for (i = 0; i < p - d; i++) {
            int gap = x[i + d] - x[i];
            if (gap < g) {
                int adj = (g - gap) / 2;
                x[i + d] += adj;
                x[i] -= adj;
            }
        }
    }
}

/* Noise term of one excitation frame: (g * noise[k]) / 2^shift (+ 2 * o[k]).
 * Division is signed and truncates toward zero, so the bias added before the arithmetic shift is exact
 * (the product fits int32); lanes are independent and the arithmetic matches the scalar loop bit for bit. */
static void iexc_noise_add(int32_t *o, const short *noise, int n, int g, int sh, int add2)
{
    int k = 0;
#if defined(ZBI_HAVE_AVX2)
    {
        const __m128i zero = _mm_setzero_si128();
        const __m128i gv = _mm_set1_epi32(g);
        const __m128i biasv = _mm_set1_epi32((1 << sh) - 1);
        const __m128i cnt31 = _mm_cvtsi32_si128(31);
        const __m128i cnt = _mm_cvtsi32_si128(sh);
        for (; k + 3 < n; k += 4) {
            __m128i n4 = _mm_loadl_epi64((const __m128i *)(noise + k));
            __m128i prod = _mm_madd_epi16(_mm_unpacklo_epi16(n4, zero), gv);
            __m128i b = _mm_and_si128(_mm_sra_epi32(prod, cnt31), biasv);
            __m128i q = _mm_sra_epi32(_mm_add_epi32(prod, b), cnt);
            if (add2) q = _mm_add_epi32(q, _mm_slli_epi32(_mm_loadu_si128((const __m128i *)(o + k)), 1));
            _mm_storeu_si128((__m128i *)(o + k), q);
        }
    }
#elif defined(__aarch64__) && defined(__ARM_NEON)
    {
        const int32x4_t gv = vdupq_n_s32(g);
        const int32x4_t biasv = vdupq_n_s32((1 << sh) - 1);
        const int32x4_t shv = vdupq_n_s32(-sh);
        for (; k + 3 < n; k += 4) {
            int32x4_t prod = vmulq_s32(vmovl_s16(vld1_s16(noise + k)), gv);
            int32x4_t b = vandq_s32(vshrq_n_s32(prod, 31), biasv);
            int32x4_t q = vshlq_s32(vaddq_s32(prod, b), shv);
            if (add2) q = vaddq_s32(q, vshlq_n_s32(vld1q_s32(o + k), 1));
            vst1q_s32(o + k, q);
        }
    }
#endif
    for (; k < n; k++) {
        int32_t v = (g * (int32_t)noise[k]) / (1 << sh);
        o[k] = add2 ? v + o[k] * 2 : v;
    }
}

/* FUN_18010e0d4 without MBE: pulses (int Hz), Q13 voiced FIR with 41-mark history, Q13/Q14 noise -> Q14 excitation */
static int iexcitation(ZbVoice *v, const int32_t *f0, int nfr, int n, int shift, int32_t *out)
{
    unsigned char *mark = (unsigned char *)calloc((size_t)n + 1, 1);
    int i, s = 0, m, k;
    if (!mark) { for (i = 0; i < n; i++) out[i] = 0; return -1; }
    const int g = shift == 40 ? v->g40_i : v->g80_i;
    for (i = 0; i < nfr && s < n; i++, s += shift) {
        int f = f0[i];
        if ((float)f <= 3.0f) f = 0;
        else {
            unsigned T;
            if ((float)v->iexc_prevf0 <= 3.0f) { mark[s] = 1; v->iexc_last = s; }
            T = (unsigned)v->rate / (unsigned)f;
            if (T) {
                for (m = s; m < s + shift; m++) {
                    unsigned kk = (unsigned)(m - v->iexc_last) / T, q;
                    if (kk >= 1) {
                        int step = (int)T, base = v->iexc_last;
                        for (q = 0; q < kk; q++) {
                            int pos = step + base;
                            if (pos < 0) mark[0] = 1;
                            else if (pos < n) mark[pos] = 1;
                            step += (int)T;
                            v->iexc_last = m;
                            base = m;
                        }
                    }
                }
            }
        }
        v->iexc_prevf0 = f;
    }
    v->iexc_last -= n;
    for (i = 0; i < n; i++) out[i] = 0;
    if (v->ihist_valid)
        for (i = 0; i < 41; i++)
            if (v->ihist[i])
                for (k = 0; k < 41; k++)
                    if (i + k >= 41 && i + k - 41 < n) out[i + k - 41] += v->hv_i[k];
    for (m = 0; m < n; m++)
        if (mark[m])
            for (k = 0; k < 41 && m + k < n; k++) out[m + k] += v->hv_i[k];
    if (n >= 41) memcpy(v->ihist, mark + n - 41, 41);
    else {
        unsigned char h[41];
        memcpy(h, v->ihist + n, (size_t)(41 - n));
        memcpy(h + 41 - n, mark, (size_t)n);
        memcpy(v->ihist, h, 41);
    }
    v->ihist_valid = 1;
    for (i = 0; i < nfr && (i + 1) * shift <= n; i++) {
        int r = zb_rand(v), off = shift + r % (1024 - 2 * shift);
        int32_t *o = out + i * shift;
        if ((float)f0[i] <= 3.0f)
            iexc_noise_add(o, v->noise_i + off, shift, g, 13, 0);
        else
            iexc_noise_add(o, v->noise_uv_i + off, shift, g, 14, 1);
    }
    free(mark);
    return 0;
}

/* FUN_18003b460: Q15 cosines -> int LPC (Q30 polynomials, LSP pairs consumed in a permuted order) */
static void ilsp2lpc(const int *c, int p, int *a)
{
    int64_t P[34], Q[34], P2[34], Q2[34];
    int n = p / 2, i, j;
    P[0] = (int64_t)1 << 30; P[1] = (int64_t)c[0] * -65536;
    Q[0] = (int64_t)1 << 30; Q[1] = (int64_t)c[1] * -65536;
    for (i = 1; i < n; i++) {
        int idx = (i % 2 == 0) ? 2 * i : (n % 2 == 0 ? 2 * (n - i) : 2 * (n - i) - 2);
        int64_t d = (int64_t)c[idx] * -2, e = (int64_t)c[idx + 1] * -2;
        P2[0] = Q2[0] = (int64_t)1 << 30;
        P2[i + 1] = ((d * P[i]) >> 15) + P[i - 1] * 2;
        Q2[i + 1] = ((e * Q[i]) >> 15) + Q[i - 1] * 2;
        for (j = i; j > 1; j--) {
            P2[j] = ((d * P[j - 1]) >> 15) + P[j - 2] + P[j];
            Q2[j] = ((e * Q[j - 1]) >> 15) + Q[j - 2] + Q[j];
        }
        P2[1] = ((d * P[0]) >> 15) + P[1];
        Q2[1] = ((e * Q[0]) >> 15) + Q[1];
        for (j = 0; j <= i + 1; j++) { P[j] = P2[j]; Q[j] = Q2[j]; }
    }
    for (j = 1; j <= n; j++) {
        int64_t s = (Q[j] - Q[j - 1]) + P[j] + P[j - 1], t = (P[j] + P[j - 1]) - (Q[j] - Q[j - 1]);
        a[j - 1] = (int)(s / 32768);
        a[p - j] = (int)(t / 32768);
    }
}

static short softclip(float y)
{
    double x = fabs((double)y);
    if (x > 31000.0) {
        float r = (float)(32767.0 - exp((x - 31000.0) * -1.0 * 0.0005000000237487257) * 1767.0);
        if (!(y > 0.0f)) r = r * -1.0f;
        return (short)(int)r;
    }
    return (short)(int)y;
}

#if defined(ZBI_HAVE_AVX2)
static int zbi_have_avx2(void) {
    static int v = -1;
    if (v < 0) v = __builtin_cpu_supports("avx2") ? 1 : 0;
    return v;
}
/* Computes one frame of the all-pole integer filter with AVX2; the int64 tap sum is exact
 * (no overflow, same value in any order), so the output is bit-identical to the scalar loop. */
__attribute__((target("avx2")))
static int isynth_run_avx2(short *B, int p, const int *ar, int g, const int32_t *exc, int shift, short *out, int tries)
{
    for (int n = 0; n < shift; n++) {
        int64_t acc = (int64_t)exc[n] * g * 4;
        __m256i vsum = _mm256_setzero_si256();
        int k = 0;
        for (; k + 7 < p; k += 8) {
            __m256i b32 = _mm256_cvtepi16_epi32(_mm_loadu_si128((const __m128i *)(B + n + k)));
            __m256i a = _mm256_loadu_si256((const __m256i *)(ar + k));
            __m256i be = _mm256_mul_epi32(b32, a);
            __m256i bo = _mm256_mul_epi32(_mm256_srli_epi64(b32, 32), _mm256_srli_epi64(a, 32));
            vsum = _mm256_add_epi64(vsum, _mm256_add_epi64(be, bo));
        }
        __m128i s128 = _mm_add_epi64(_mm256_castsi256_si128(vsum), _mm256_extracti128_si256(vsum, 1));
        int64_t sum = _mm_cvtsi128_si64(s128) + _mm_cvtsi128_si64(_mm_srli_si128(s128, 8));
        for (; k < p; k++) sum += (int64_t)B[n + k] * ar[k];
        acc -= sum;
        acc >>= 16;
        int y = acc < -0x8000 ? -0x8000 : (acc > 0x7fff ? 0x7fff : (int)acc);
        B[n + p] = (short)y;
        if (tries < 5 && (y > 31000 || y < -31000)) return 1;
        out[n] = softclip((float)y);
    }
    return 0;
}
#endif

#if defined(__aarch64__) && defined(__ARM_NEON)
/* Exact int64 tap sum (cannot overflow, independent of summation order); four taps per step. */
static int isynth_run_neon(short *B, int p, const int *ar, int g, const int32_t *exc, int shift, short *out, int tries)
{
    for (int n = 0; n < shift; n++) {
        int64_t acc = (int64_t)exc[n] * g * 4;
        int64x2_t s0 = vdupq_n_s64(0), s1 = s0;
        int k = 0;
        for (; k + 3 < p; k += 4) {
            int32x4_t b32 = vmovl_s16(vld1_s16(B + n + k));
            int32x4_t a = vld1q_s32(ar + k);
            s0 = vaddq_s64(s0, vmull_s32(vget_low_s32(b32), vget_low_s32(a)));
            s1 = vaddq_s64(s1, vmull_s32(vget_high_s32(b32), vget_high_s32(a)));
        }
        int64_t sum = vgetq_lane_s64(s0, 0) + vgetq_lane_s64(s0, 1) +
                      vgetq_lane_s64(s1, 0) + vgetq_lane_s64(s1, 1);
        for (; k < p; k++) sum += (int64_t)B[n + k] * ar[k];
        acc -= sum;
        acc >>= 16;
        int y = acc < -0x8000 ? -0x8000 : (acc > 0x7fff ? 0x7fff : (int)acc);
        B[n + p] = (short)y;
        if (tries < 5 && (y > 31000 || y < -31000)) return 1;
        out[n] = softclip((float)y);
    }
    return 0;
}
#endif

/* FUN_18006c250 */
static void isynth(ZbVoice *v, const int32_t *lsf, int p, const int32_t *gain, const int32_t *exc, int nfr, int shift, short *out)
{
    short *B = (short *)malloc(sizeof(short) * (size_t)(p + shift));
    int c[64], a[64], ar[64];
    int u, n, k;
    if (!B) { memset(out, 0, sizeof(short) * (size_t)nfr * (size_t)shift); return; }
    memcpy(B, v->isyn_hist, sizeof(short) * p);
    for (u = 0; u < nfr; u++) {
        int G = gain[u], g = 0, tries = 0, gi;
        if (G != 0) {
            gi = (G + 0x80) / 0x100;
            if (gi > 1330) gi = 1330;
            g = zb_exp1331[gi];
        }
        for (k = 0; k < p; k++) {
            int ci = lsf[u * p + k] / 8;
            if (ci < 0) ci = 0;
            if (ci > 2047) ci = 2047;
            c[k] = zb_cos2048[ci];
        }
        ilsp2lpc(c, p, a);
        /* Reversing the coefficients once per frame turns the tap loop into an ascending walk over
         * both B and the coefficients. Integer addition is associative and the sum cannot overflow
         * (|B| < 2^15, |a| < 2^32, 24 terms < 2^51), so the filter output is unchanged; the straight
         * memory access is what the compiler can vectorise. */
        for (k = 0; k < p; k++) ar[k] = a[p - 1 - k];
        for (;;) {
            int bad = 0;
            tries++;
#if defined(ZBI_HAVE_AVX2)
            if (zbi_have_avx2()) {
                bad = isynth_run_avx2(B, p, ar, g, exc + u * shift, shift, out + u * shift, tries);
            } else
#elif defined(__aarch64__) && defined(__ARM_NEON)
            if (1) {
                bad = isynth_run_neon(B, p, ar, g, exc + u * shift, shift, out + u * shift, tries);
            } else
#endif
            for (n = 0; n < shift; n++) {
                int64_t acc = (int64_t)exc[u * shift + n] * g * 4;
                int y;
                for (k = 0; k < p; k++) acc += -(int64_t)B[n + k] * ar[k];
                acc >>= 16;
                y = acc < -0x8000 ? -0x8000 : (acc > 0x7fff ? 0x7fff : (int)acc);
                B[n + p] = (short)y;
                if (tries < 5 && (y > 31000 || y < -31000)) { bad = 1; break; }
                out[u * shift + n] = softclip((float)y);
            }
            if (!bad) break;
            {
                float fac = 0.99f, mm = 0.99f;
                for (k = 0; k < p; k++) { a[k] = (int)((float)a[k] * fac); fac = fac * mm; }
                for (k = 0; k < p; k++) ar[k] = a[p - 1 - k];
            }
        }
        memmove(B, B + shift, sizeof(short) * p);
    }
    memcpy(v->isyn_hist, B, sizeof(short) * p);
    free(B);
}

/* one LSF chunk: phones [ph0, ph0+nph), frames [T0, T0+nfr) of the utterance matrices */
void zb_vocoder_int_chunk(ZbVoice *v, const ZbUtt *u, const int *phfr, const int *blk, int nblk, int first, int last,
                          const int32_t *f0, int32_t *lsf, int32_t *gain, int T0, int nfr, short *pcm)
{
    const int p = 24, shift = v->shift, head = first ? 10 : 0, tail = last ? 10 : 0;
    int32_t *L = lsf + (size_t)T0 * p, *exc;
    int r, b, ph = 0, f = 0;
    (void)u;
    if (nfr <= 0) return;
    /* FUN_1800a1db0 */
    if (head + tail < nfr) {
        for (r = 0; r < head; r++) memcpy(L + r * p, L + head * p, sizeof(int32_t) * p);
        for (r = nfr - tail; r < nfr; r++) memcpy(L + r * p, L + (nfr - tail - 1) * p, sizeof(int32_t) * p);
    } else {
        memset(L, 0, sizeof(int32_t) * (size_t)nfr * p);
        memset(gain + T0, 0, sizeof(int32_t) * (size_t)nfr);
    }
    for (r = 0; r < nfr; r++) isharpen(&v->cfg, L + r * p, p);
    zb_ilsf_repair(L, nfr, p);
    exc = (int32_t *)malloc(sizeof(int32_t) * (size_t)nfr * (size_t)shift);
    if (!exc) return;
    for (b = 0; b < nblk; b++) {   /* synthesis blocks of the chunk (FUN_180074968) */
        int nf = 0, k;
        for (k = 0; k < blk[b]; k++) nf += phfr[ph + k];
        ph += blk[b];
        if (iexcitation(v, f0 + T0 + f, nf, nf * shift, shift, exc + (size_t)f * shift) < 0) break;
        isynth(v, L + (size_t)f * p, p, gain + T0 + f, exc + (size_t)f * shift, nf, shift, pcm + (size_t)(T0 + f) * shift);
        f += nf;
    }
    free(exc);
}
