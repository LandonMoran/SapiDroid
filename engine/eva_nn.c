/* eva_nn.c - Eva's acoustic network (M1033Eva.TDAT), reconstructed from MSTTSEngine_OneCore.dll 10.3.21207.
 * Function addresses are VAs in that DLL (image base 0x180000000).  See notes/eva_dnn.md.
 * Keep -ffp-contract=off: every float statement below mirrors one SSE scalar instruction sequence. */
/* fileno() is POSIX: ask for it explicitly, or a compiler that treats implicit declarations as errors
 * (GCC 14 and later) rejects this file. */
#define _POSIX_C_SOURCE 200809L
#include "eva_nn.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#if defined(__unix__) || defined(__ANDROID__)
#include <pthread.h>
#include <unistd.h>
#define EVA_THREADS 1
#endif
#if defined(__APPLE__) || defined(__unix__)
#define EVA_MMAP 1   /* ClassicVoices: like zf1_dat.c (ZF1_DAT_MMAP), map the data read-only */
#endif
#ifdef EVA_MMAP
#include <sys/mman.h>
#include <unistd.h>
#endif
#if defined(__SSE2__) && (defined(__x86_64__) || defined(__i386__))
#include <emmintrin.h>
#include <immintrin.h>
#define EVA_HAVE_SSE2 1
#define EVA_HAVE_AVX2 1
#elif defined(__ARM_NEON)
#include <arm_neon.h>
#define EVA_HAVE_NEON 1
#endif

uint8_t *eva_map_file(const char *path, long *size, size_t *maplen) {
    FILE *f = fopen(path, "rb");
    uint8_t *p;
    long n;
    *maplen = 0;
    if (!f) return NULL;
    fseek(f, 0, SEEK_END); n = ftell(f); fseek(f, 0, SEEK_SET);
    if (n <= 0) { fclose(f); return NULL; }
#ifdef EVA_MMAP
    {
        void *m = mmap(NULL, (size_t)n, PROT_READ, MAP_PRIVATE, fileno(f), 0);
        if (m != MAP_FAILED) { fclose(f); *size = n; *maplen = (size_t)n; return (uint8_t *)m; }
    }
#endif
    p = malloc((size_t)n);
    if (!p || fread(p, 1, (size_t)n, f) != (size_t)n) { free(p); fclose(f); return NULL; }
    fclose(f);
    *size = n;
    return p;
}

void eva_unmap_file(uint8_t *p, size_t maplen) {
    if (!p) return;
#ifdef EVA_MMAP
    if (maplen) { munmap(p, maplen); return; }
#endif
    (void)maplen;
    free(p);
}

static uint32_t rd32(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }
static uint16_t rd16(const uint8_t *p) { return (uint16_t)(p[0] | p[1] << 8); }
static float rdf(const uint8_t *p) { float f; uint32_t u = rd32(p); memcpy(&f, &u, 4); return f; }
static int pad64(int n) { return (n + 63) & ~63; }
static void *zalloc(size_t n) { void *p = calloc(1, n ? n : 1); return p; }

/* ---- MLPLinearTransform ---- */

/* SSE3Int8Impl init FUN_180127050 (base FUN_180126d14) */
static int lin_init(EvaLin *L, int type, const uint8_t *W, int stride, const uint8_t *bias, int in, int out,
                    const uint8_t *rowscale) {
    memset(L, 0, sizeof *L);
    L->type = type; L->in = in; L->out = out; L->inpad = pad64(in); L->stride = stride;
    if (type == EVA_LIN_INT16) {     /* Sarah addition: CSSE3Int16Impl init FUN_180126ddc; weight scale set by the caller (wscale) */
        L->W16 = (const int16_t *)W;
        L->bias = (W != bias) ? (const float *)bias : NULL;   /* +0x42: bias only when its offset differs */
        L->q16 = zalloc(sizeof(int16_t) * (size_t)L->inpad);
        return L->q16 ? 0 : -1;
    }
    if (type == EVA_LIN_INT8) {
        L->W = (const int8_t *)W; L->rowscale = (const float *)rowscale; L->bias = (const float *)bias;
        /* q (int8) followed by its int16 sign-extended copy, aligned by pad64. */
        L->q = zalloc((size_t)L->inpad + 2 * (size_t)L->inpad);
        return L->q ? 0 : -1;
    }
    if (type == EVA_LIN_SCALING) {   /* CScaling init FUN_180127000: W = per-dim scale, "bias" = offset */
        L->scale = (const float *)W; L->bias = (const float *)bias;
        return 0;
    }
    return -1;                       /* float / int16 layers do not occur in Eva */
}

/* x86 scalar semantics used by the engine */
static float sse_max(float a, float b) { return a > b ? a : b; }   /* maxss a,b */
static float sse_min(float a, float b) { return a < b ? a : b; }   /* minss a,b */

/* SSE3Int8Impl forward FUN_180052810 (batch 1).  Dynamic symmetric int8 quantisation of the input:
 *   FUN_18005295c: m = max(max x, |min x|) (maxss/minss chain, then comiss), range = 4*m
 *   q[i] = (int8)((int)(x[i] * (127.5/range) + 128.5) + 0x80)          (cvttss2si, byte add)
 *   FUN_1800529cc: s_j = sum_i q[i]*W[j][i] over inpad columns, exact int32 (punpcklbw/psraw/pmaddwd), cvtdq2ps
 *   y_j = rowscale_j * s_j; y_j = (range/127.5) * y_j; y_j = bias_j + y_j */
/* Integer dot products.  The scalar loop sums exact int32 products; integer addition is associative
 * and the product range cannot overflow int32 (int8) or wraps mod 2^32 the same way for int16, so a
 * SIMD sum in a different order returns the identical value. */
#if defined(EVA_HAVE_AVX2)
__attribute__((target("avx2")))
static int32_t dot8_avx2(const int16_t *restrict q16, const int8_t *restrict w, int n) {
    int i = 0;
    __m256i acc = _mm256_setzero_si256();
    for (; i + 15 < n; i += 16) {
        __m256i qv = _mm256_loadu_si256((const __m256i *)(q16 + i));
        __m256i wv = _mm256_cvtepi8_epi16(_mm_loadu_si128((const __m128i *)(w + i)));
        acc = _mm256_add_epi32(acc, _mm256_madd_epi16(qv, wv));
    }
    __m128i lo = _mm256_castsi256_si128(acc), hi = _mm256_extracti128_si256(acc, 1);
    __m128i s128 = _mm_add_epi32(lo, hi);
    int32_t s = _mm_cvtsi128_si32(s128);
    s += _mm_cvtsi128_si32(_mm_srli_si128(s128, 4));
    s += _mm_cvtsi128_si32(_mm_srli_si128(s128, 8));
    s += _mm_cvtsi128_si32(_mm_srli_si128(s128, 12));
    for (; i < n; i++) s += (int32_t)q16[i] * (int32_t)w[i];
    return s;
}

__attribute__((target("avx2")))
static inline uint32_t hsum256_i32(__m256i a) {
    __m128i lo = _mm256_castsi256_si128(a), hi = _mm256_extracti128_si256(a, 1);
    __m128i s = _mm_add_epi32(lo, hi);
    s = _mm_add_epi32(s, _mm_srli_si128(s, 8));
    s = _mm_add_epi32(s, _mm_srli_si128(s, 4));
    return (uint32_t)_mm_cvtsi128_si32(s);
}

/* Four int8 output rows sharing the quantised input row; the input is loaded once per 16 columns. */
__attribute__((target("avx2")))
static void lin8_mv4_avx2(const int16_t *restrict q16, const int8_t *restrict W, int stride, int inpad, int out,
                          float *restrict y) {
    int j = 0;
    for (; j + 3 < out; j += 4) {
        const int8_t *w0 = W + (size_t)j * stride, *w1 = w0 + stride, *w2 = w1 + stride, *w3 = w2 + stride;
        __m256i a0 = _mm256_setzero_si256(), a1 = a0, a2 = a0, a3 = a0;
        for (int i = 0; i < inpad; i += 16) {
            __m256i qv = _mm256_loadu_si256((const __m256i *)(q16 + i));
            __m256i wv = _mm256_cvtepi8_epi16(_mm_loadu_si128((const __m128i *)(w0 + i)));
            a0 = _mm256_add_epi32(a0, _mm256_madd_epi16(qv, wv));
            wv = _mm256_cvtepi8_epi16(_mm_loadu_si128((const __m128i *)(w1 + i)));
            a1 = _mm256_add_epi32(a1, _mm256_madd_epi16(qv, wv));
            wv = _mm256_cvtepi8_epi16(_mm_loadu_si128((const __m128i *)(w2 + i)));
            a2 = _mm256_add_epi32(a2, _mm256_madd_epi16(qv, wv));
            wv = _mm256_cvtepi8_epi16(_mm_loadu_si128((const __m128i *)(w3 + i)));
            a3 = _mm256_add_epi32(a3, _mm256_madd_epi16(qv, wv));
        }
        y[j] = (float)(int32_t)hsum256_i32(a0);
        y[j + 1] = (float)(int32_t)hsum256_i32(a1);
        y[j + 2] = (float)(int32_t)hsum256_i32(a2);
        y[j + 3] = (float)(int32_t)hsum256_i32(a3);
    }
    for (; j < out; j++) {
        const int8_t *w = W + (size_t)j * stride;
        __m256i a = _mm256_setzero_si256();
        for (int i = 0; i < inpad; i += 16) {
            __m256i qv = _mm256_loadu_si256((const __m256i *)(q16 + i));
            __m256i wv = _mm256_cvtepi8_epi16(_mm_loadu_si128((const __m128i *)(w + i)));
            a = _mm256_add_epi32(a, _mm256_madd_epi16(qv, wv));
        }
        y[j] = (float)(int32_t)hsum256_i32(a);
    }
}

__attribute__((target("avx2")))
static uint32_t dot16_avx2(const int16_t *restrict q, const int16_t *restrict w, int n) {
    int i = 0;
    __m256i acc = _mm256_setzero_si256(), acc2 = _mm256_setzero_si256();
    for (; i + 31 < n; i += 32) {
        __m256i qv = _mm256_loadu_si256((const __m256i *)(q + i));
        __m256i wv = _mm256_loadu_si256((const __m256i *)(w + i));
        __m256i qv2 = _mm256_loadu_si256((const __m256i *)(q + i + 16));
        __m256i wv2 = _mm256_loadu_si256((const __m256i *)(w + i + 16));
        acc = _mm256_add_epi32(acc, _mm256_madd_epi16(qv, wv));
        acc2 = _mm256_add_epi32(acc2, _mm256_madd_epi16(qv2, wv2));
    }
    acc = _mm256_add_epi32(acc, acc2);
    if (i + 15 < n) {
        __m256i qv = _mm256_loadu_si256((const __m256i *)(q + i));
        __m256i wv = _mm256_loadu_si256((const __m256i *)(w + i));
        acc = _mm256_add_epi32(acc, _mm256_madd_epi16(qv, wv));
        i += 16;
    }
    __m128i lo = _mm256_castsi256_si128(acc), hi = _mm256_extracti128_si256(acc, 1);
    __m128i s128 = _mm_add_epi32(lo, hi);
    uint32_t s = (uint32_t)_mm_cvtsi128_si32(s128);
    s += (uint32_t)_mm_cvtsi128_si32(_mm_srli_si128(s128, 4));
    s += (uint32_t)_mm_cvtsi128_si32(_mm_srli_si128(s128, 8));
    s += (uint32_t)_mm_cvtsi128_si32(_mm_srli_si128(s128, 12));
    for (; i < n; i++) s += (uint32_t)((int32_t)q[i] * (int32_t)w[i]);
    return s;
}
static int have_avx2(void) {
    static int v = -1;
    if (v < 0) v = __builtin_cpu_supports("avx2") ? 1 : 0;
    return v;
}
#endif
#if defined(EVA_HAVE_AVX2)
__attribute__((target("avx2")))
static inline void quant_minmax_avx2(const float *x, int n, float *out_mx, float *out_mn) {
    float mx, mn;
    int i = 0;
    if (n >= 8) {
        __m256 vmax = _mm256_loadu_ps(x), vmin = vmax;
        i = 8;
        for (; i + 7 < n; i += 8) {
            __m256 v = _mm256_loadu_ps(x + i);
            vmax = _mm256_max_ps(vmax, v);
            vmin = _mm256_min_ps(vmin, v);
        }
        float tmax[8], tmin[8];
        _mm256_storeu_ps(tmax, vmax);
        _mm256_storeu_ps(tmin, vmin);
        mx = tmax[0]; mn = tmin[0];
        for (int k = 1; k < 8; k++) { if (mx <= tmax[k]) mx = tmax[k]; if (tmin[k] <= mn) mn = tmin[k]; }
    } else {
        mx = mn = x[0];
        i = 1;
    }
    for (; i < n; i++) { if (mx <= x[i]) mx = x[i]; if (x[i] <= mn) mn = x[i]; }
    *out_mx = mx; *out_mn = mn;
}

/* Exact vector form of the int8 quantisation (same mul, add, truncation and sign extension per element). */
__attribute__((target("avx2")))
static float lin8_quantize_avx2(const EvaLin *L, const float *x, int8_t *q, int16_t *q16) {
    float mx, mn;
    quant_minmax_avx2(x, L->in, &mx, &mn);
    float am = fabsf(mn);
    float m = (mx > am) ? mx : am;
    float range = m * 4.0f;
    float inv = 127.5f / range;
    float deq = range / 127.5f;
    __m256 vinv = _mm256_set1_ps(inv), vadd = _mm256_set1_ps(128.5f);
    int i = 0;
    for (; i + 7 < L->in; i += 8) {
        __m256 v = _mm256_loadu_ps(x + i);
        v = _mm256_mul_ps(vinv, v);
        v = _mm256_add_ps(v, vadd);
        __m256i t = _mm256_cvttps_epi32(v);
        t = _mm256_add_epi32(t, _mm256_set1_epi32(0x80));
        t = _mm256_srai_epi32(_mm256_slli_epi32(t, 24), 24);   /* sign-extend the low byte */
        __m128i lo = _mm256_castsi256_si128(t), hi = _mm256_extracti128_si256(t, 1);
        __m128i p16 = _mm_packs_epi32(lo, hi);
        __m128i p8 = _mm_packs_epi16(p16, p16);
        _mm_storeu_si128((__m128i *)(q16 + i), p16);
        _mm_storel_epi64((__m128i *)(q + i), p8);
    }
    for (; i < L->in; i++) {
        float v = inv * x[i];
        v = v + 128.5f;
        int t = (int)v;
        int8_t qv = (int8_t)(uint8_t)((unsigned)t + 0x80u);
        q[i] = qv;
        q16[i] = qv;
    }
    return deq;
}

/* Exact vector form of the int16 quantisation (same mul, add, truncation and 16-bit wrap per element). */
__attribute__((target("avx2")))
static float lin16_quantize_avx2(const EvaLin *L, const float *x, int16_t *q16) {
    float mx, mn;
    quant_minmax_avx2(x, L->in, &mx, &mn);
    float am = fabsf(mn);
    if (mx <= am) mx = am;
    float range = mx * 8.0f;
    float inv = 32767.5f / range;
    __m256 vinv = _mm256_set1_ps(inv), vadd = _mm256_set1_ps(32768.5f);
    int i = 0;
    for (; i + 7 < L->in; i += 8) {
        __m256 v = _mm256_loadu_ps(x + i);
        v = _mm256_mul_ps(v, vinv);
        v = _mm256_add_ps(v, vadd);
        __m256i t = _mm256_cvttps_epi32(v);
        t = _mm256_sub_epi32(t, _mm256_set1_epi32(0x8000));
        __m128i lo = _mm256_castsi256_si128(t), hi = _mm256_extracti128_si256(t, 1);
        __m128i p16 = _mm_packs_epi32(lo, hi);
        _mm_storeu_si128((__m128i *)(q16 + i), p16);
    }
    for (; i < L->in; i++) {
        float v = x[i] * inv;
        v = v + 32768.5f;
        q16[i] = (int16_t)(uint16_t)((unsigned)(int)v - 0x8000u);
    }
    return range / 32767.5f;
}
#endif

static int32_t dot8(const int8_t *restrict q, const int16_t *restrict q16, const int8_t *restrict w, int n) {
    int i = 0;
    int32_t s = 0;
    (void)q16;
#if defined(EVA_HAVE_SSE2)
    __m128i acc = _mm_setzero_si128();
    for (; i + 15 < n; i += 16) {
        __m128i qv = _mm_loadu_si128((const __m128i *)(q + i));
        __m128i wv = _mm_loadu_si128((const __m128i *)(w + i));
        __m128i qlo = _mm_srai_epi16(_mm_unpacklo_epi8(qv, qv), 8);
        __m128i qhi = _mm_srai_epi16(_mm_unpackhi_epi8(qv, qv), 8);
        __m128i wlo = _mm_srai_epi16(_mm_unpacklo_epi8(wv, wv), 8);
        __m128i whi = _mm_srai_epi16(_mm_unpackhi_epi8(wv, wv), 8);
        acc = _mm_add_epi32(acc, _mm_madd_epi16(qlo, wlo));
        acc = _mm_add_epi32(acc, _mm_madd_epi16(qhi, whi));
    }
    s = _mm_cvtsi128_si32(acc);
    s += _mm_cvtsi128_si32(_mm_srli_si128(acc, 4));
    s += _mm_cvtsi128_si32(_mm_srli_si128(acc, 8));
    s += _mm_cvtsi128_si32(_mm_srli_si128(acc, 12));
#elif defined(EVA_HAVE_NEON)
    int32x4_t acc = vdupq_n_s32(0);
    for (; i + 15 < n; i += 16) {
        int8x16_t qv = vld1q_s8(q + i);
        int8x16_t wv = vld1q_s8(w + i);
        int16x8_t qlo = vmovl_s8(vget_low_s8(qv));
        int16x8_t qhi = vmovl_s8(vget_high_s8(qv));
        int16x8_t wlo = vmovl_s8(vget_low_s8(wv));
        int16x8_t whi = vmovl_s8(vget_high_s8(wv));
        acc = vmlal_s16(acc, vget_low_s16(qlo), vget_low_s16(wlo));
        acc = vmlal_s16(acc, vget_high_s16(qlo), vget_high_s16(wlo));
        acc = vmlal_s16(acc, vget_low_s16(qhi), vget_low_s16(whi));
        acc = vmlal_s16(acc, vget_high_s16(qhi), vget_high_s16(whi));
    }
    s = vgetq_lane_s32(acc, 0) + vgetq_lane_s32(acc, 1) + vgetq_lane_s32(acc, 2) + vgetq_lane_s32(acc, 3);
#endif
    for (; i < n; i++) s += (int32_t)q[i] * (int32_t)w[i];
    return s;
}

static uint32_t dot16(const int16_t *restrict q, const int16_t *restrict w, int n) {
    int i = 0;
    uint32_t s = 0;
#if defined(EVA_HAVE_SSE2)
    __m128i acc = _mm_setzero_si128();
    for (; i + 7 < n; i += 8) {
        __m128i qv = _mm_loadu_si128((const __m128i *)(q + i));
        __m128i wv = _mm_loadu_si128((const __m128i *)(w + i));
        acc = _mm_add_epi32(acc, _mm_madd_epi16(qv, wv));
    }
    s = (uint32_t)_mm_cvtsi128_si32(acc);
    s += (uint32_t)_mm_cvtsi128_si32(_mm_srli_si128(acc, 4));
    s += (uint32_t)_mm_cvtsi128_si32(_mm_srli_si128(acc, 8));
    s += (uint32_t)_mm_cvtsi128_si32(_mm_srli_si128(acc, 12));
#elif defined(EVA_HAVE_NEON)
    int32x4_t acc = vdupq_n_s32(0);
    for (; i + 7 < n; i += 8) {
        int16x8_t qv = vld1q_s16(q + i);
        int16x8_t wv = vld1q_s16(w + i);
        acc = vmlal_s16(acc, vget_low_s16(qv), vget_low_s16(wv));
        acc = vmlal_s16(acc, vget_high_s16(qv), vget_high_s16(wv));
    }
    s = (uint32_t)vgetq_lane_s32(acc, 0) + (uint32_t)vgetq_lane_s32(acc, 1) +
        (uint32_t)vgetq_lane_s32(acc, 2) + (uint32_t)vgetq_lane_s32(acc, 3);
#endif
    for (; i < n; i++) s += (uint32_t)((int32_t)q[i] * (int32_t)w[i]);
    return s;
}

static void lin8_fwd(const EvaLin *L, const float *x, float *y) {
    int16_t *q16 = (int16_t *)(L->q + L->inpad);
    float deq;
#if defined(EVA_HAVE_AVX2)
    if (have_avx2()) {
        deq = lin8_quantize_avx2(L, x, L->q, q16);
    } else
#endif
    {
        float mx = x[0], mn = x[0];
        for (int i = 1; i < L->in; i++) { mx = sse_max(mx, x[i]); mn = sse_min(mn, x[i]); }
        float am = fabsf(mn);
        float m = (mx > am) ? mx : am;
        float range = m * 4.0f;
        float inv = 127.5f / range;
        deq = range / 127.5f;
        for (int i = 0; i < L->in; i++) {
            float v = inv * x[i];
            v = v + 128.5f;
            int t = (int)v;                              /* cvttss2si */
            int8_t qv = (int8_t)(uint8_t)((unsigned)t + 0x80u);
            L->q[i] = qv;
            q16[i] = qv;
        }
    }
#if defined(EVA_HAVE_AVX2)
    if (have_avx2()) {
        lin8_mv4_avx2(q16, L->W, L->stride, L->inpad, L->out, y);
    } else
#endif
    for (int j = 0; j < L->out; j++) {
        const int8_t *w = L->W + (size_t)j * L->stride;
        y[j] = (float)dot8(L->q, q16, w, L->inpad);
    }
    for (int j = 0; j < L->out; j++) {
        float v = L->rowscale[2 * j] * y[j];
        v = deq * v;
        y[j] = L->bias[j] + v;
    }
}

/* Sarah addition: CSSE3Int16Impl forward FUN_180126200 (batch rows are quantised one by one, so batching changes nothing) [S]; the dot
 * product FUN_1801273a4 [V disasm]: pmaddwd + paddd over pad64(in) columns of the zero-padded input, four int32 lanes
 * summed at the end - an exact int32 sum with wrap-around (FUN_180125580 / FUN_180127340 is the NEON class, a stub on x64):
 *   FUN_180135884: m = max(max x, |min x|), range = 8*m;  FUN_180124c30: inv = 32767.5/range, deq = range/32767.5
 *   FUN_1801358f4: q[i] = (int16)((int)(x[i]*inv + 32768.5) - 0x8000)
 *   y_j = (float)sum_i q[i]*W[j][i];  y_j = wdeq*y_j (wdeq = w*(1/32767.5), w = header +0x24);  y_j = deq*y_j;
 *   y_j = bias_j + y_j when the layer has a bias (+0x42) */
static void lin16_fwd(const EvaLin *L, const float *x, float *y) {
    float mx = x[0], mn = x[0];
    for (int i = 1; i < L->in; i++) { if (mx <= x[i]) mx = x[i]; if (x[i] <= mn) mn = x[i]; }
    float am = fabsf(mn);
    if (mx <= am) mx = am;
    float range = mx * 8.0f;
    float inv = 32767.5f / range, deq = range / 32767.5f;
    for (int i = 0; i < L->in; i++) {
        float v = x[i] * inv;
        v = v + 32768.5f;
        L->q16[i] = (int16_t)(uint16_t)((unsigned)(int)v - 0x8000u);
    }
#if defined(EVA_HAVE_AVX2)
    if (have_avx2()) {
        for (int j = 0; j < L->out; j++) {
            const int16_t *w = (const int16_t *)((const uint8_t *)L->W16 + (size_t)j * L->stride);
            y[j] = (float)(int32_t)dot16_avx2(L->q16, w, L->in);   /* paddd wraps */
        }
    } else
#endif
    for (int j = 0; j < L->out; j++) {
        const int16_t *w = (const int16_t *)((const uint8_t *)L->W16 + (size_t)j * L->stride);
        y[j] = (float)(int32_t)dot16(L->q16, w, L->in);   /* paddd wraps */
    }
    if (L->bias) for (int j = 0; j < L->out; j++) { float v = L->wdeq * y[j]; v = deq * v; y[j] = L->bias[j] + v; }
    else for (int j = 0; j < L->out; j++) { float v = L->wdeq * y[j]; y[j] = deq * v; }
}

/* CScaling forward FUN_1800718d0: y = x*scale + bias */
static void lin_scale_fwd(const EvaLin *L, const float *x, float *y) {
    for (int j = 0; j < L->out; j++) { float t = x[j] * L->scale[j]; y[j] = t + L->bias[j]; }
}

static void lin_fwd(const EvaLin *L, const float *x, float *y) {
    if (L->type == EVA_LIN_INT8) lin8_fwd(L, x, y);
    else if (L->type == EVA_LIN_INT16) lin16_fwd(L, x, y);   /* Sarah */
    else lin_scale_fwd(L, x, y);
}

/* ---- batched feed-forward layers (Sarah and Matilda have no recurrent layer) ---- */
#define EVA_BATCH 16

/* Same arithmetic as lin16_fwd's quantisation, for one row of a batch.  Returns deq for the row. */
static float lin16_quantize_row(const EvaLin *L, const float *x, int16_t *q16) {
#if defined(EVA_HAVE_AVX2)
    if (have_avx2()) return lin16_quantize_avx2(L, x, q16);
#endif
    float mx = x[0], mn = x[0];
    for (int i = 1; i < L->in; i++) { if (mx <= x[i]) mx = x[i]; if (x[i] <= mn) mn = x[i]; }
    float am = fabsf(mn);
    if (mx <= am) mx = am;
    float range = mx * 8.0f;
    float inv = 32767.5f / range, deq = range / 32767.5f;
    for (int i = 0; i < L->in; i++) {
        float v = x[i] * inv;
        v = v + 32768.5f;
        q16[i] = (int16_t)(uint16_t)((unsigned)(int)v - 0x8000u);
    }
    return deq;
}

#if defined(EVA_HAVE_AVX2)
__attribute__((target("avx2")))
static inline uint32_t hsum256_u32(__m256i a) {
    __m128i lo = _mm256_castsi256_si128(a), hi = _mm256_extracti128_si256(a, 1);
    __m128i s = _mm_add_epi32(lo, hi);
    s = _mm_add_epi32(s, _mm_srli_si128(s, 8));
    s = _mm_add_epi32(s, _mm_srli_si128(s, 4));
    return (uint32_t)_mm_cvtsi128_si32(s);
}
__attribute__((target("avx2")))
static void lin16_mv_batch_avx2(const int16_t *restrict q, int qstride, const int16_t *restrict W,
                                int stride_bytes, int in, int out, int nr, float *restrict y, int ystride) {
    for (int j = 0; j < out; j++) {
        const int16_t *w = (const int16_t *)((const uint8_t *)W + (size_t)j * (size_t)stride_bytes);
        for (int b0 = 0; b0 < nr; b0 += 8) {
            int ng = nr - b0 < 8 ? nr - b0 : 8;
            const int16_t *qb = q + (size_t)b0 * (size_t)qstride;
            const int16_t *q0 = qb, *q1 = ng > 1 ? qb + qstride : q0, *q2 = ng > 2 ? qb + 2 * (size_t)qstride : q0;
            const int16_t *q3 = ng > 3 ? qb + 3 * (size_t)qstride : q0, *q4 = ng > 4 ? qb + 4 * (size_t)qstride : q0;
            const int16_t *q5 = ng > 5 ? qb + 5 * (size_t)qstride : q0, *q6 = ng > 6 ? qb + 6 * (size_t)qstride : q0;
            const int16_t *q7 = ng > 7 ? qb + 7 * (size_t)qstride : q0;
            __m256i a0 = _mm256_setzero_si256(), a1 = a0, a2 = a0, a3 = a0, a4 = a0, a5 = a0, a6 = a0, a7 = a0;
            int i = 0;
            for (; i + 15 < in; i += 16) {
                __m256i wv = _mm256_loadu_si256((const __m256i *)(w + i));
                a0 = _mm256_add_epi32(a0, _mm256_madd_epi16(_mm256_loadu_si256((const __m256i *)(q0 + i)), wv));
                a1 = _mm256_add_epi32(a1, _mm256_madd_epi16(_mm256_loadu_si256((const __m256i *)(q1 + i)), wv));
                a2 = _mm256_add_epi32(a2, _mm256_madd_epi16(_mm256_loadu_si256((const __m256i *)(q2 + i)), wv));
                a3 = _mm256_add_epi32(a3, _mm256_madd_epi16(_mm256_loadu_si256((const __m256i *)(q3 + i)), wv));
                a4 = _mm256_add_epi32(a4, _mm256_madd_epi16(_mm256_loadu_si256((const __m256i *)(q4 + i)), wv));
                a5 = _mm256_add_epi32(a5, _mm256_madd_epi16(_mm256_loadu_si256((const __m256i *)(q5 + i)), wv));
                a6 = _mm256_add_epi32(a6, _mm256_madd_epi16(_mm256_loadu_si256((const __m256i *)(q6 + i)), wv));
                a7 = _mm256_add_epi32(a7, _mm256_madd_epi16(_mm256_loadu_si256((const __m256i *)(q7 + i)), wv));
            }
            if (i + 7 < in) {
                __m256i wv = _mm256_zextsi128_si256(_mm_loadu_si128((const __m128i *)(w + i)));
                a0 = _mm256_add_epi32(a0, _mm256_madd_epi16(_mm256_zextsi128_si256(_mm_loadu_si128((const __m128i *)(q0 + i))), wv));
                a1 = _mm256_add_epi32(a1, _mm256_madd_epi16(_mm256_zextsi128_si256(_mm_loadu_si128((const __m128i *)(q1 + i))), wv));
                a2 = _mm256_add_epi32(a2, _mm256_madd_epi16(_mm256_zextsi128_si256(_mm_loadu_si128((const __m128i *)(q2 + i))), wv));
                a3 = _mm256_add_epi32(a3, _mm256_madd_epi16(_mm256_zextsi128_si256(_mm_loadu_si128((const __m128i *)(q3 + i))), wv));
                a4 = _mm256_add_epi32(a4, _mm256_madd_epi16(_mm256_zextsi128_si256(_mm_loadu_si128((const __m128i *)(q4 + i))), wv));
                a5 = _mm256_add_epi32(a5, _mm256_madd_epi16(_mm256_zextsi128_si256(_mm_loadu_si128((const __m128i *)(q5 + i))), wv));
                a6 = _mm256_add_epi32(a6, _mm256_madd_epi16(_mm256_zextsi128_si256(_mm_loadu_si128((const __m128i *)(q6 + i))), wv));
                a7 = _mm256_add_epi32(a7, _mm256_madd_epi16(_mm256_zextsi128_si256(_mm_loadu_si128((const __m128i *)(q7 + i))), wv));
                i += 8;
            }
            uint32_t s[8];
            s[0] = hsum256_u32(a0); s[1] = hsum256_u32(a1); s[2] = hsum256_u32(a2); s[3] = hsum256_u32(a3);
            s[4] = hsum256_u32(a4); s[5] = hsum256_u32(a5); s[6] = hsum256_u32(a6); s[7] = hsum256_u32(a7);
            for (; i < in; i++) {
                int32_t wv = w[i];
                s[0] += (uint32_t)((int32_t)q0[i] * wv); s[1] += (uint32_t)((int32_t)q1[i] * wv);
                s[2] += (uint32_t)((int32_t)q2[i] * wv); s[3] += (uint32_t)((int32_t)q3[i] * wv);
                s[4] += (uint32_t)((int32_t)q4[i] * wv); s[5] += (uint32_t)((int32_t)q5[i] * wv);
                s[6] += (uint32_t)((int32_t)q6[i] * wv); s[7] += (uint32_t)((int32_t)q7[i] * wv);
            }
            for (int k = 0; k < ng; k++) y[(size_t)(b0 + k) * (size_t)ystride + j] = (float)(int32_t)s[k];
        }
    }
}
#endif

static void lin16_batch_fwd(const EvaLin *L, const float *x, int xstride, int nr, int16_t *q, int qstride,
                            float *y, int ystride) {
    float deq[EVA_BATCH];
    for (int b = 0; b < nr; b++) deq[b] = lin16_quantize_row(L, x + (size_t)b * (size_t)xstride, q + (size_t)b * (size_t)qstride);
#if defined(EVA_HAVE_AVX2)
    if (have_avx2()) {
        lin16_mv_batch_avx2(q, qstride, L->W16, L->stride, L->in, L->out, nr, y, ystride);
    } else
#endif
    {
        for (int j = 0; j < L->out; j++) {
            const int16_t *w = (const int16_t *)((const uint8_t *)L->W16 + (size_t)j * (size_t)L->stride);
            for (int b = 0; b < nr; b++) {
                y[(size_t)b * (size_t)ystride + j] =
                    (float)(int32_t)dot16(q + (size_t)b * (size_t)qstride, w, L->in);
            }
        }
    }
    /* Same per-element order as lin16_fwd: wdeq, then deq, then bias. */
    for (int b = 0; b < nr; b++) {
        float *yr = y + (size_t)b * (size_t)ystride;
        if (L->bias) for (int j = 0; j < L->out; j++) { float v = L->wdeq * yr[j]; v = deq[b] * v; yr[j] = L->bias[j] + v; }
        else for (int j = 0; j < L->out; j++) { float v = L->wdeq * yr[j]; yr[j] = deq[b] * v; }
    }
}

static void lin_scale_batch_fwd(const EvaLin *L, const float *x, int xstride, int nr, float *y, int ystride) {
    for (int b = 0; b < nr; b++) {
        const float *xr = x + (size_t)b * (size_t)xstride;
        float *yr = y + (size_t)b * (size_t)ystride;
        for (int j = 0; j < L->out; j++) { float t = xr[j] * L->scale[j]; yr[j] = t + L->bias[j]; }
    }
}

/* ---- MLPNonLinearTransform: CSigmoidImpl FUN_18006fcc0 / FUN_180135d70, CHyperbolicTangentImpl FUN_180135bd0 /
 * FUN_180135b54.  Both call the CRT (expf, tanhf): 1/(expf(-x)+1).  [bit-exact caveat: UCRT expf/tanhf] ---- */
#if defined(EVA_HAVE_AVX2)
__attribute__((target("avx2")))
static int eva_tanh8_avx2(__m256 x, __m256 *out)
{
    const __m256 signmask = _mm256_castsi256_ps(_mm256_set1_epi32((int)0x80000000u));
    const __m256 ax = _mm256_andnot_ps(signmask, x);
    const __m256i ix = _mm256_castps_si256(ax);
    const __m256i lo_bad = _mm256_cmpgt_epi32(_mm256_set1_epi32(0x24000000), ix);
    const __m256i hi_bad = _mm256_cmpgt_epi32(ix, _mm256_set1_epi32(0x41afffff));
    if (!_mm256_testz_si256(_mm256_or_si256(lo_bad, hi_bad), _mm256_or_si256(lo_bad, hi_bad))) return 0;

    /* tanh branch selection on |x| */
    __m256i ge1_i = _mm256_cmpgt_epi32(ix, _mm256_set1_epi32(0x3f7fffff));
    __m256 ge1 = _mm256_castsi256_ps(ge1_i);
    __m256 two = _mm256_set1_ps(2.0f), one = _mm256_set1_ps(1.0f);
    __m256 arg = _mm256_mul_ps(two, ax);
    /* negative argument when |x| < 1: xor sign bit where !ge1 */
    __m256 neg_for_small = _mm256_andnot_ps(ge1, signmask);
    arg = _mm256_xor_ps(arg, neg_for_small);

    /* expm1f */
    __m256i hx = _mm256_and_si256(_mm256_castps_si256(arg), _mm256_set1_epi32(0x7fffffff));
    /* exclude |arg| < 2^-25 */
    if (!_mm256_testz_si256(_mm256_cmpgt_epi32(_mm256_set1_epi32(0x33000000), hx),
                            _mm256_cmpgt_epi32(_mm256_set1_epi32(0x33000000), hx))) return 0;
    __m256i xsb = _mm256_and_si256(_mm256_castps_si256(arg), _mm256_set1_epi32((int)0x80000000u));
    __m256i neg_i = _mm256_cmpeq_epi32(xsb, _mm256_set1_epi32((int)0x80000000u));

    __m256i gt_i = _mm256_cmpgt_epi32(hx, _mm256_set1_epi32(0x3eb17217)); /* hx > 0x3eb17218 -> compare > 0x3eb17218? fix later */
    /* fix: hx > 0x3eb17218 */
    gt_i = _mm256_cmpgt_epi32(hx, _mm256_set1_epi32(0x3eb17218));
    __m256i lt_i = _mm256_cmpgt_epi32(_mm256_set1_epi32(0x3f851592), hx);
    __m256i isA_i = _mm256_and_si256(gt_i, lt_i);
    __m256i isB_i = _mm256_and_si256(gt_i, _mm256_xor_si256(lt_i, _mm256_set1_epi32(-1)));
    __m256i zero = _mm256_setzero_si256();

    __m256 ln2hi = _mm256_castsi256_ps(_mm256_set1_epi32(0x3f317180));
    __m256 ln2lo = _mm256_castsi256_ps(_mm256_set1_epi32(0x3717f7d1));
    __m256 invln2 = _mm256_castsi256_ps(_mm256_set1_epi32(0x3fb8aa3b));

    /* Branch A */
    __m256 x_sub = _mm256_sub_ps(arg, ln2hi);
    __m256 x_add = _mm256_add_ps(arg, ln2hi);
    __m256 a_hi = _mm256_blendv_ps(x_sub, x_add, _mm256_castsi256_ps(neg_i));
    __m256 a_lo = _mm256_xor_ps(ln2lo, _mm256_and_ps(_mm256_castsi256_ps(neg_i), signmask));
    __m256i a_k = _mm256_sub_epi32(_mm256_setzero_si256(), _mm256_set1_epi32(1));
    a_k = _mm256_blendv_epi8(_mm256_set1_epi32(1), a_k, neg_i);

    /* Branch B */
    __m256 half = _mm256_set1_ps(0.5f);
    __m256 kf = _mm256_add_ps(_mm256_mul_ps(invln2, arg), _mm256_blendv_ps(half, _mm256_sub_ps(_mm256_setzero_ps(), half), _mm256_castsi256_ps(neg_i)));
    __m256i b_k = _mm256_cvttps_epi32(kf);
    __m256 b_t = _mm256_cvtepi32_ps(b_k);
    __m256 b_hi = _mm256_sub_ps(arg, _mm256_mul_ps(b_t, ln2hi));
    __m256 b_lo = _mm256_mul_ps(b_t, ln2lo);

    __m256 hi = _mm256_blendv_ps(arg, _mm256_blendv_ps(b_hi, a_hi, _mm256_castsi256_ps(isA_i)), _mm256_castsi256_ps(gt_i));
    __m256 lo = _mm256_blendv_ps(_mm256_setzero_ps(), _mm256_blendv_ps(b_lo, a_lo, _mm256_castsi256_ps(isA_i)), _mm256_castsi256_ps(gt_i));
    __m256i k = _mm256_blendv_epi8(_mm256_setzero_si256(), _mm256_blendv_epi8(b_k, a_k, isA_i), gt_i);
    __m256 xred = _mm256_blendv_ps(arg, _mm256_sub_ps(hi, lo), _mm256_castsi256_ps(gt_i));
    __m256 c = _mm256_blendv_ps(_mm256_setzero_ps(), _mm256_sub_ps(_mm256_sub_ps(hi, xred), lo), _mm256_castsi256_ps(gt_i));

    __m256 hfx = _mm256_mul_ps(half, xred);
    __m256 hxs = _mm256_mul_ps(xred, hfx);
    __m256 q1 = _mm256_castsi256_ps(_mm256_set1_epi32((int)0xbd088889u));
    __m256 q2 = _mm256_castsi256_ps(_mm256_set1_epi32(0x3ad00d01));
    __m256 q3 = _mm256_castsi256_ps(_mm256_set1_epi32((int)0xb8a670cdu));
    __m256 q4 = _mm256_castsi256_ps(_mm256_set1_epi32(0x36867e54));
    __m256 q5 = _mm256_castsi256_ps(_mm256_set1_epi32((int)0xb457edbbu));
    __m256 r1 = _mm256_add_ps(one, _mm256_mul_ps(hxs, _mm256_add_ps(q1, _mm256_mul_ps(hxs,
        _mm256_add_ps(q2, _mm256_mul_ps(hxs, _mm256_add_ps(q3, _mm256_mul_ps(hxs,
        _mm256_add_ps(q4, _mm256_mul_ps(hxs, q5))))))))));
    __m256 three = _mm256_set1_ps(3.0f), six = _mm256_set1_ps(6.0f);
    __m256 t2 = _mm256_sub_ps(three, _mm256_mul_ps(r1, hfx));
    __m256 e = _mm256_mul_ps(hxs, _mm256_div_ps(_mm256_sub_ps(r1, t2), _mm256_sub_ps(six, _mm256_mul_ps(xred, t2))));
    __m256 res_k0 = _mm256_sub_ps(xred, _mm256_sub_ps(_mm256_mul_ps(xred, e), hxs));
    __m256 e2 = _mm256_sub_ps(_mm256_mul_ps(xred, _mm256_sub_ps(e, c)), c);
    e2 = _mm256_sub_ps(e2, hxs);

    __m256 res_m1 = _mm256_sub_ps(_mm256_mul_ps(half, _mm256_sub_ps(xred, e2)), half);
    __m256 p1_a = _mm256_sub_ps(_mm256_setzero_ps(), _mm256_mul_ps(two, _mm256_sub_ps(e2, _mm256_add_ps(xred, half))));
    __m256 p1_b = _mm256_add_ps(one, _mm256_mul_ps(two, _mm256_sub_ps(xred, e2)));
    __m256 m_lt = _mm256_cmp_ps(xred, _mm256_set1_ps(-0.25f), _CMP_LT_OQ);
    __m256 res_p1 = _mm256_blendv_ps(p1_b, p1_a, m_lt);

    __m256i k_top = _mm256_slli_epi32(k, 23);
    __m256 ybig = _mm256_sub_ps(one, _mm256_sub_ps(e2, xred));
    __m256 res_big = _mm256_sub_ps(_mm256_castsi256_ps(_mm256_add_epi32(_mm256_castps_si256(ybig), k_top)), one);

    __m256i m_lt23 = _mm256_cmpgt_epi32(_mm256_set1_epi32(23), k);
    __m256i m_ge2 = _mm256_cmpgt_epi32(k, _mm256_set1_epi32(1));
    __m256i m_kpos = _mm256_and_si256(m_ge2, _mm256_cmpgt_epi32(_mm256_set1_epi32(57), k)); /* 2..56 */
    __m256i tbits = _mm256_sub_epi32(_mm256_set1_epi32(0x3f800000), _mm256_srlv_epi32(_mm256_set1_epi32(0x1000000), k));
    __m256 ylt = _mm256_sub_ps(_mm256_castsi256_ps(tbits), _mm256_sub_ps(e2, xred));
    __m256 res_lt = _mm256_castsi256_ps(_mm256_add_epi32(_mm256_castps_si256(ylt), k_top));
    __m256i tgbits = _mm256_slli_epi32(_mm256_sub_epi32(_mm256_set1_epi32(0x7f), k), 23);
    __m256 yge = _mm256_add_ps(_mm256_sub_ps(xred, _mm256_add_ps(e2, _mm256_castsi256_ps(tgbits))), one);
    __m256 res_ge = _mm256_castsi256_ps(_mm256_add_epi32(_mm256_castps_si256(yge), k_top));
    __m256 res_kpos = _mm256_blendv_ps(res_ge, res_lt, _mm256_castsi256_ps(m_lt23));

    __m256i m_km1 = _mm256_cmpeq_epi32(k, _mm256_set1_epi32(-1));
    __m256i m_kp1 = _mm256_cmpeq_epi32(k, _mm256_set1_epi32(1));
    __m256i m_kbig = _mm256_or_si256(_mm256_cmpgt_epi32(_mm256_set1_epi32(-1), k), _mm256_cmpgt_epi32(k, _mm256_set1_epi32(56)));
    __m256 res = res_k0;
    res = _mm256_blendv_ps(res, res_m1, _mm256_castsi256_ps(m_km1));
    res = _mm256_blendv_ps(res, res_p1, _mm256_castsi256_ps(m_kp1));
    res = _mm256_blendv_ps(res, res_big, _mm256_castsi256_ps(m_kbig));
    res = _mm256_blendv_ps(res, res_kpos, _mm256_castsi256_ps(m_kpos));

    __m256 denom = _mm256_add_ps(res, two);
    __m256 z_ge = _mm256_sub_ps(one, _mm256_div_ps(two, denom));
    __m256 z_lt = _mm256_div_ps(_mm256_xor_ps(res, signmask), denom);
    __m256 z = _mm256_blendv_ps(z_lt, z_ge, ge1);
    z = _mm256_xor_ps(z, _mm256_and_ps(x, signmask));
    *out = z;
    return 1;
}

__attribute__((target("avx2")))
static void eva_tanhf_avx2_to(float *dst, const float *src, int n) {
    int i = 0;
    for (; i + 7 < n; i += 8) {
        __m256 xv = _mm256_loadu_ps(src + i), r;
        if (eva_tanh8_avx2(xv, &r)) _mm256_storeu_ps(dst + i, r);
        else { for (int k = 0; k < 8; k++) dst[i + k] = tanhf(src[i + k]); }
    }
    for (; i < n; i++) dst[i] = tanhf(src[i]);
}
static float sigm(float x) { float e = expf(-x); return 1.0f / (e + 1.0f); }
/* Exact glibc 2.39 expf (flt-32, table + double polynomial), vectorized 8-wide. */
static const uint64_t EVA_EXPF_TAB[32] = {
    0x3ff0000000000000ull, 0x3fefd9b0d3158574ull, 0x3fefb5586cf9890full, 0x3fef9301d0125b51ull,
    0x3fef72b83c7d517bull, 0x3fef54873168b9aaull, 0x3fef387a6e756238ull, 0x3fef1e9df51fdee1ull,
    0x3fef06fe0a31b715ull, 0x3feef1a7373aa9cbull, 0x3feedea64c123422ull, 0x3feece086061892dull,
    0x3feebfdad5362a27ull, 0x3feeb42b569d4f82ull, 0x3feeab07dd485429ull, 0x3feea47eb03a5585ull,
    0x3feea09e667f3bcdull, 0x3fee9f75e8ec5f74ull, 0x3feea11473eb0187ull, 0x3feea589994cce13ull,
    0x3feeace5422aa0dbull, 0x3feeb737b0cdc5e5ull, 0x3feec49182a3f090ull, 0x3feed503b23e255dull,
    0x3feee89f995ad3adull, 0x3feeff76f2fb5e47ull, 0x3fef199bdd85529cull, 0x3fef3720dcef9069ull,
    0x3fef5818dcfba487ull, 0x3fef7c97337b9b5full, 0x3fefa4afa2a490daull, 0x3fefd0765b6e4540ull
};

__attribute__((target("avx2")))
static inline __m256d eva_expf4_avx2(__m256d xd) {
    const __m256d invln2n = _mm256_set1_pd(0x1.71547652b82fep+5);
    const __m256d shift = _mm256_set1_pd(0x1.8p+52);
    const __m256d c0 = _mm256_set1_pd(0x1.c6af84b912394p-20);
    const __m256d c1 = _mm256_set1_pd(0x1.ebfce50fac4f3p-13);
    const __m256d c2 = _mm256_set1_pd(0x1.62e42ff0c52d6p-6);
    const __m256d one = _mm256_set1_pd(1.0);
    __m256d z = _mm256_mul_pd(invln2n, xd);
    __m256d kdraw = _mm256_add_pd(z, shift);
    __m256i ki64 = _mm256_castpd_si256(kdraw);
    __m256d kd = _mm256_sub_pd(kdraw, shift);
    __m256d r = _mm256_sub_pd(z, kd);
    __m256i idx64 = _mm256_and_si256(ki64, _mm256_set1_epi64x(31));
    __m128i lo = _mm256_castsi256_si128(idx64), hi = _mm256_extracti128_si256(idx64, 1);
    __m128i idx = _mm_unpacklo_epi64(_mm_shuffle_epi32(lo, 0x88), _mm_shuffle_epi32(hi, 0x88));
    __m256i tb = _mm256_i32gather_epi64((const long long *)EVA_EXPF_TAB, idx, 8);
    tb = _mm256_add_epi64(tb, _mm256_slli_epi64(ki64, 47));
    __m256d s = _mm256_castsi256_pd(tb);
    __m256d zz = _mm256_add_pd(_mm256_mul_pd(c0, r), c1);
    __m256d r2 = _mm256_mul_pd(r, r);
    __m256d y = _mm256_add_pd(_mm256_mul_pd(c2, r), one);
    y = _mm256_add_pd(_mm256_mul_pd(zz, r2), y);
    return _mm256_mul_pd(y, s);
}

__attribute__((target("avx2")))
static inline int eva_expf8_avx2(__m256 xf, __m256 *out) {
    __m256i ix = _mm256_castps_si256(xf);
    __m256i abstop = _mm256_and_si256(_mm256_srli_epi32(ix, 20), _mm256_set1_epi32(0x7ff));
    __m256i bad = _mm256_cmpgt_epi32(abstop, _mm256_set1_epi32(0x42a));
    if (!_mm256_testz_si256(bad, bad)) return 0;
    __m256d lo = _mm256_cvtps_pd(_mm256_castps256_ps128(xf));
    __m256d hi = _mm256_cvtps_pd(_mm256_extractf128_ps(xf, 1));
    __m128 rlo = _mm256_cvtpd_ps(eva_expf4_avx2(lo));
    __m128 rhi = _mm256_cvtpd_ps(eva_expf4_avx2(hi));
    *out = _mm256_insertf128_ps(_mm256_castps128_ps256(rlo), rhi, 1);
    return 1;
}

__attribute__((target("avx2")))
static void eva_sigmf_avx2(float *y, int n) {
    const __m256 signmask = _mm256_castsi256_ps(_mm256_set1_epi32((int)0x80000000u));
    const __m256 one = _mm256_set1_ps(1.0f);
    int i = 0;
    for (; i + 7 < n; i += 8) {
        __m256 x = _mm256_loadu_ps(y + i), e;
        __m256 nx = _mm256_xor_ps(x, signmask);
        if (eva_expf8_avx2(nx, &e)) {
            __m256 r = _mm256_div_ps(one, _mm256_add_ps(e, one));
            _mm256_storeu_ps(y + i, r);
        } else {
            for (int k = 0; k < 8; k++) y[i + k] = sigm(y[i + k]);
        }
    }
    for (; i < n; i++) y[i] = sigm(y[i]);
}
#endif

static void tanh_fwd_to(float *dst, const float *src, int n) {
#if defined(EVA_HAVE_AVX2)
    if (have_avx2()) { eva_tanhf_avx2_to(dst, src, n); return; }
#endif
    for (int i = 0; i < n; i++) dst[i] = tanhf(src[i]);
}

static void tanh_fwd(float *y, int n) {
    tanh_fwd_to(y, y, n);
}

/* Independent elementwise gate arithmetic (same per-element rounding as the scalar loops). */
static void prep_arr(float *restrict dst, const float *restrict g, const float *restrict c,
                     const float *restrict peep, int n) {
    for (int j = 0; j < n; j++) dst[j] = g[j] + c[j] * peep[j];
}

static void cell_update(float *restrict cnew, const float *restrict fg, const float *restrict c,
                        const float *restrict ig, const float *restrict t, int n) {
    for (int j = 0; j < n; j++) {
        float a = fg[j] * c[j];
        float b = ig[j] * t[j];
        cnew[j] = a + b;
    }
}

static void gate_mul(float *restrict dst, const float *restrict a, const float *restrict b, int n) {
    for (int j = 0; j < n; j++) dst[j] = a[j] * b[j];
}

static void sigm_fwd(float *y, int n) {
#if defined(EVA_HAVE_AVX2)
    if (have_avx2()) { eva_sigmf_avx2(y, n); return; }
#endif
    for (int i = 0; i < n; i++) y[i] = sigm(y[i]);
}
static void act_fwd(int act, float *y, int n) {
    if (act == EVA_ACT_SIGMOID) sigm_fwd(y, n);
    else if (act == EVA_ACT_TANH) tanh_fwd(y, n);
}

/* ---- layers ---- */

/* CMLPDNNLayer init FUN_1801239a0.  Header (0x28 bytes, data offsets relative to header+0x28):
 *   +0 in, +4 out, +8 activation, +0xc linear type, +0x10 weight row stride, +0x14 weights, +0x18 bias,
 *   +0x1c alignment, +0x20 row scales (8-byte records), +0x24 float (unused by the int8 path) */
static int dnn_init(EvaLayer *l, const uint8_t *h) {
    const uint8_t *d = h + 0x28;
    l->kind = 0; l->in = (int)rd32(h); l->out = (int)rd32(h + 4); l->act = (int)rd32(h + 8);
    int lt = (int)rd32(h + 0xc), stride = (int)rd16(h + 0x10);
    if (l->act != EVA_ACT_NOOP && l->act != EVA_ACT_SIGMOID && l->act != EVA_ACT_TANH) return -1;
    if (lin_init(&l->lin, lt, d + rd32(h + 0x14), stride, d + rd32(h + 0x18), l->in, l->out, d + rd32(h + 0x20)))
        return -1;
    if (lt == EVA_LIN_INT16) {   /* FUN_180126ddc: pf[1] = w * 3.0518044e-5f (0x38000080 = 1/32767.5) */
        float w = rdf(h + 0x24);
        l->lin.wdeq = w * 3.05180438e-5f;
    }
    l->y = zalloc(sizeof(float) * (size_t)pad64(l->out));
    return l->y ? 0 : -1;
}

/* CMLPLSTMSVDLayer init FUN_180123e80 -> FUN_180123ae0, weights FUN_1801240c0 (U, V) + FUN_1801241e0 (projection).
 * Header u32 fields (offsets relative to the header): +0 in, +4 out, +8 0x101, +0xc u16 align, +0xe u16 SVD rank,
 * +0x10 u16 cell, +0x12 u16 projection linear type, +0x14 u16 gate linear type, +0x18 f32 c0, +0x1c f32 h0,
 * +0x28 proj rowscales, +0x30 V rowscales, +0x38 U rowscales, +0x40 gate bias, +0x4c V weights, +0x50 U weights,
 * +0x54 u16 U stride, +0x56 u16 V stride, +0x58 proj weights, +0x5c u16 proj stride (0 = no projection),
 * +0x60 peephole i (nonzero = 4 gates; 0 = coupled input/forget), +0x64 peephole f, +0x68 peephole o */
static int lstm_init(EvaLayer *l, const uint8_t *h) {
    l->kind = 1; l->in = (int)rd32(h); l->out = (int)rd32(h + 4);
    l->rank = rd16(h + 0xe); l->cell = rd16(h + 0x10);
    int ptype = rd16(h + 0x12), gtype = rd16(h + 0x14);
    l->c0 = rdf(h + 0x18); l->h0 = rdf(h + 0x1c);
    if (rd32(h + 0x60) == 0 || rd16(h + 0x5c) == 0) return -1;   /* only the 4-gate projected variant is ported */
    l->catpad = pad64(l->in + l->out); l->rankpad = pad64(l->rank);
    int ng = 4 * l->cell;
    float *zeros = zalloc(sizeof(float) * (size_t)ng);          /* param_1[5]: zero bias for U and P */
    if (!zeros) return -1;
    if (lin_init(&l->U, gtype, h + rd32(h + 0x50), rd16(h + 0x54), (const uint8_t *)zeros, l->catpad, l->rank,
                 h + rd32(h + 0x38))) return -1;
    if (lin_init(&l->V, gtype, h + rd32(h + 0x4c), rd16(h + 0x56), h + rd32(h + 0x40), l->rankpad, ng,
                 h + rd32(h + 0x30))) return -1;
    if (lin_init(&l->P, ptype, h + rd32(h + 0x58), rd16(h + 0x5c), (const uint8_t *)zeros, l->cell, l->out,
                 h + rd32(h + 0x28))) return -1;
    l->peep_i = (const float *)(h + rd32(h + 0x60));
    l->peep_f = (const float *)(h + rd32(h + 0x64));
    l->peep_o = (const float *)(h + rd32(h + 0x68));
    size_t C = (size_t)l->cell;
    l->c = zalloc(4 * C); l->h = zalloc(4 * (size_t)l->out); l->cat = zalloc(4 * (size_t)l->catpad);
    l->urank = zalloc(4 * (size_t)l->rankpad); l->gates = zalloc(4 * (size_t)ng); l->tmp = zalloc(4 * C);
    l->ig = zalloc(4 * C); l->fg = zalloc(4 * C); l->og = zalloc(4 * C); l->cnew = zalloc(4 * C); l->m = zalloc(4 * C);
    l->y = zalloc(4 * (size_t)pad64(l->out));
    return (l->c && l->h && l->cat && l->urank && l->gates && l->tmp && l->ig && l->fg && l->og && l->cnew && l->m && l->y)
        ? 0 : -1;
}

/* LSTM slot 2 FUN_1801243c0 */
static void lstm_reset(EvaLayer *l) {
    for (int j = 0; j < l->cell; j++) l->c[j] = l->c0;
    for (int j = 0; j < l->out; j++) l->h[j] = l->h0;
}

/* LSTM step FUN_180123760: slot 14 FUN_180124300 (SVD gates), FUN_180124550 (i, f), FUN_18012442c (c),
 * FUN_180083814 (o, m, projection), then c_prev = c_new, h_prev = y.
 * Gate blocks in the V output: [0,C) input (peephole +0x60), [C,2C) forget (+0x64), [2C,3C) cell, [3C,4C) output (+0x68). */
static void lstm_fwd(EvaLayer *l, const float *x) {
    int C = l->cell;
    memcpy(l->cat, x, sizeof(float) * (size_t)l->in);
    memcpy(l->cat + l->in, l->h, sizeof(float) * (size_t)l->out);
    lin_fwd(&l->U, l->cat, l->urank);
    lin_fwd(&l->V, l->urank, l->gates);
    /* FUN_180124550 (4-gate branch, flag +0xd3 set) */
    prep_arr(l->fg, l->gates + C, l->c, l->peep_f, C);
    prep_arr(l->ig, l->gates, l->c, l->peep_i, C);
    sigm_fwd(l->fg, C);                                                    /* -> +0x78 */
    sigm_fwd(l->ig, C);                                                    /* -> +0x70 */
    /* FUN_18012442c */
    tanh_fwd(l->gates + 2 * C, C);
    cell_update(l->cnew, l->fg, l->c, l->ig, l->gates + 2 * C, C);
    /* FUN_180083814 */
    prep_arr(l->og, l->gates + 3 * C, l->cnew, l->peep_o, C);
    tanh_fwd_to(l->tmp, l->cnew, C);
    sigm_fwd(l->og, C);                                                    /* -> +0x88 */
    gate_mul(l->m, l->og, l->tmp, C);                                      /* -> +0xa0 */
    lin_fwd(&l->P, l->m, l->y);
    memcpy(l->c, l->cnew, sizeof(float) * (size_t)C);
    memcpy(l->h, l->y, sizeof(float) * (size_t)l->out);
}

/* ---- file ---- */

/* TDAT (FUN_180124b18, FUN_1801249e4 / FUN_180124854 version 3):
 *   +0x00 GUID(16), +0x10 u32 version (3), +0x14 u32 offset of {u32 in, u32 out}, +0x18 u32 offset of the layer
 *   table {u32 n; u32 off[n]} (layer offsets relative to the table), +0x1c optional (0) */
EvaNet *eva_net_load(const char *path, char *err, int errlen) {
    EvaNet *n = zalloc(sizeof *n);
    if (!n) return NULL;
    n->file = eva_map_file(path, &n->size, &n->maplen);
    if (!n->file) { snprintf(err, errlen, "cannot read %s", path); free(n); return NULL; }
    const uint8_t *d = n->file;
    if (n->size < 0x30 || rd32(d + 0x10) != 3) { eva_net_free(n); snprintf(err, errlen, "not a version-3 TDAT"); return NULL; }
    n->in = (int)rd32(d + rd32(d + 0x14)); n->out = (int)rd32(d + rd32(d + 0x14) + 4);
    uint32_t t = rd32(d + 0x18);
    n->nlayers = (int)rd32(d + t);
    n->L = zalloc(sizeof(EvaLayer) * (size_t)n->nlayers);
    for (int i = 0; i < n->nlayers; i++) {
        uint32_t o = t + rd32(d + t + 4 + 4 * i);
        if (o + 0x70 > (uint32_t)n->size) { snprintf(err, errlen, "layer %d out of range", i); eva_net_free(n); return NULL; }
        uint32_t type = rd32(d + o + 8);
        int r = type < 0xff ? dnn_init(&n->L[i], d + o) : type == 0x101 ? lstm_init(&n->L[i], d + o) : -1;
        if (r) { snprintf(err, errlen, "layer %d (type %#x) unsupported", i, type); eva_net_free(n); return NULL; }
    }
    eva_net_reset(n);
    return n;
}

void eva_net_reset(EvaNet *n) {
    for (int i = 0; i < n->nlayers; i++) if (n->L[i].kind == 1) lstm_reset(&n->L[i]);
}

const float *eva_net_forward(EvaNet *n, const float *x) {
    const float *cur = x;
    for (int i = 0; i < n->nlayers; i++) {
        EvaLayer *l = &n->L[i];
        if (l->kind == 0) { lin_fwd(&l->lin, cur, l->y); act_fwd(l->act, l->y, l->out); }
        else lstm_fwd(l, cur);
        cur = l->y;
    }
    return cur;
}

int eva_net_is_feedforward(const EvaNet *n) {
    if (!n) return 0;
    for (int i = 0; i < n->nlayers; i++) if (n->L[i].kind != 0) return 0;
    return 1;
}

static void net_forward_rows_one(EvaNet *n, const float *X, int rows, int xstride, float *Y, int ystride) {
    for (int r = 0; r < rows; r++) {
        const float *y = eva_net_forward(n, X + (size_t)r * (size_t)xstride);
        memcpy(Y + (size_t)r * (size_t)ystride, y, sizeof(float) * (size_t)n->out);
    }
}

/* Feed-forward range [start, end) with private scratch buffers; returns 0 on success, -1 on allocation failure. */
static int net_forward_range_ff(EvaNet *n, const float *X, float *Y, int start, int end, int xstride, int ystride,
                                int row_stride, int qstride) {
    float *bufA = (float *)malloc(sizeof(float) * EVA_BATCH * (size_t)row_stride);
    float *bufB = (float *)malloc(sizeof(float) * EVA_BATCH * (size_t)row_stride);
    int16_t *q = (int16_t *)malloc(sizeof(int16_t) * EVA_BATCH * (size_t)qstride);
    if (!bufA || !bufB || !q) { free(bufA); free(bufB); free(q); return -1; }
    int rc = 0;
    for (int s = start; s < end; s += EVA_BATCH) {
        int nr = end - s < EVA_BATCH ? end - s : EVA_BATCH;
        const float *cur = X + (size_t)s * (size_t)xstride;
        int curstride = xstride;
        float *dst = bufA;
        for (int i = 0; i < n->nlayers; i++) {
            EvaLayer *l = &n->L[i];
            if (l->lin.type == EVA_LIN_INT16) lin16_batch_fwd(&l->lin, cur, curstride, nr, q, qstride, dst, row_stride);
            else lin_scale_batch_fwd(&l->lin, cur, curstride, nr, dst, row_stride);
            for (int b = 0; b < nr; b++) act_fwd(l->act, dst + (size_t)b * (size_t)row_stride, l->out);
            cur = dst;
            curstride = row_stride;
            dst = (dst == bufA) ? bufB : bufA;
        }
        for (int b = 0; b < nr; b++)
            memcpy(Y + (size_t)(s + b) * (size_t)ystride, cur + (size_t)b * (size_t)curstride,
                   sizeof(float) * (size_t)n->out);
    }
    free(bufA); free(bufB); free(q);
    return rc;
}

#if defined(EVA_THREADS)
typedef struct {
    EvaNet *n;
    const float *X;
    float *Y;
    int start, end, xstride, ystride, row_stride, qstride, rc;
} EvaBatchJob;

static void *eva_batch_worker(void *arg) {
    EvaBatchJob *j = (EvaBatchJob *)arg;
    j->rc = net_forward_range_ff(j->n, j->X, j->Y, j->start, j->end, j->xstride, j->ystride, j->row_stride, j->qstride);
    return NULL;
}
#endif

void eva_net_forward_batch(EvaNet *n, const float *X, int rows, int xstride, float *Y, int ystride) {
    if (rows <= 0) return;
    if (!n) return;
    if (!eva_net_is_feedforward(n)) { net_forward_rows_one(n, X, rows, xstride, Y, ystride); return; }
    int supported = 1, maxw = n->in, max_inpad = 0;
    for (int i = 0; i < n->nlayers; i++) {
        EvaLayer *l = &n->L[i];
        if (l->kind != 0 || (l->lin.type != EVA_LIN_INT16 && l->lin.type != EVA_LIN_SCALING)) { supported = 0; break; }
        if (l->out > maxw) maxw = l->out;
        if (l->lin.type == EVA_LIN_INT16 && l->lin.inpad > max_inpad) max_inpad = l->lin.inpad;
    }
    if (!supported) { net_forward_rows_one(n, X, rows, xstride, Y, ystride); return; }
    int row_stride = ((maxw + 15) & ~15) + 16;   /* pad and offset rows to avoid 4 KB cache aliasing */
    int qstride = max_inpad + 32;
#if defined(EVA_HAVE_AVX2)
    (void)have_avx2();   /* initialise the CPU feature cache before any worker thread reads it */
#endif
#if defined(EVA_THREADS)
    int ncpu = 1;
    long online = sysconf(_SC_NPROCESSORS_ONLN);
    if (online > 1) ncpu = online > 4 ? 4 : (int)online;
    if (ncpu > rows / 16) ncpu = rows / 16;
    if (ncpu >= 2) {
        pthread_t th[3];
        EvaBatchJob jobs[4];
        int made[4] = {0, 0, 0, 0};
        for (int i = 0; i < ncpu; i++) {
            jobs[i].n = n; jobs[i].X = X; jobs[i].Y = Y;
            jobs[i].start = (int)((long)rows * i / ncpu);
            jobs[i].end = (int)((long)rows * (i + 1) / ncpu);
            jobs[i].xstride = xstride; jobs[i].ystride = ystride;
            jobs[i].row_stride = row_stride; jobs[i].qstride = qstride; jobs[i].rc = 0;
        }
        for (int i = 1; i < ncpu; i++) made[i] = pthread_create(&th[i], NULL, eva_batch_worker, &jobs[i]) == 0;
        jobs[0].rc = net_forward_range_ff(n, X, Y, jobs[0].start, jobs[0].end, xstride, ystride, row_stride, qstride);
        int failed = jobs[0].rc != 0;
        for (int i = 1; i < ncpu; i++) {
            if (made[i]) {
                pthread_join(th[i], NULL);
                if (jobs[i].rc != 0) failed = 1;
            } else {
                jobs[i].rc = net_forward_range_ff(n, X, Y, jobs[i].start, jobs[i].end, xstride, ystride, row_stride, qstride);
                if (jobs[i].rc != 0) failed = 1;
            }
        }
        if (!failed) return;
        net_forward_rows_one(n, X, rows, xstride, Y, ystride);
        return;
    }
#endif
    if (net_forward_range_ff(n, X, Y, 0, rows, xstride, ystride, row_stride, qstride) != 0)
        net_forward_rows_one(n, X, rows, xstride, Y, ystride);
}

static void lin_free(EvaLin *L) { free(L->q); free(L->q16); }
void eva_net_free(EvaNet *n) {
    if (!n) return;
    for (int i = 0; n->L && i < n->nlayers; i++) {
        EvaLayer *l = &n->L[i];
        lin_free(&l->lin); lin_free(&l->U); lin_free(&l->V); lin_free(&l->P);
        if (l->kind == 1) free((void *)l->U.bias);
        free(l->c); free(l->h); free(l->cat); free(l->urank); free(l->gates); free(l->tmp); free(l->ig); free(l->fg);
        free(l->og); free(l->cnew); free(l->m); free(l->y);
    }
    free(n->L); eva_unmap_file(n->file, n->maplen); free(n);
}
