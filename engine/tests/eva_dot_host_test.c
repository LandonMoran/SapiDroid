#define _POSIX_C_SOURCE 200809L
/* Regression test for engine/eva_nn.c: SIMD/scalar kernel equality (AVX2 and AArch64 NEON),
 * odd/zero tails, exact activation edge values, TDAT loader bounds checks and EvaPool batches.
 * Build: cc -std=c99 -O2 -Iengine engine/tests/eva_dot_host_test.c -lm -pthread
 */
#include <assert.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include "../eva_nn.c"

static uint32_t rng_state = 0x12345678u;
static uint32_t rnd(void) { rng_state = rng_state * 1664525u + 1013904223u; return rng_state; }
static float fbits(uint32_t u) { float f; memcpy(&f, &u, 4); return f; }
static uint32_t bits(float f) { uint32_t u; memcpy(&u, &f, 4); return u; }
static int ulp_close(float a, float b, uint32_t max_ulp) {
    if (isnan(a) && isnan(b)) return 1;
    uint32_t ua = bits(a), ub = bits(b);
    if (ua == ub) return 1;
    if ((ua & 0x7fffffffu) == 0 && (ub & 0x7fffffffu) == 0) return 1;
    if (((ua ^ ub) & 0x80000000u) != 0) return 0;
    uint32_t ia = ua & 0x7fffffffu, ib = ub & 0x7fffffffu;
    uint32_t d = ia > ib ? ia - ib : ib - ia;
    return d <= max_ulp;
}
static int feq(float a, float b) { return memcmp(&a, &b, 4) == 0; }

static float randf(void) {
    static const float special[] = { 0.0f, -0.0f, 1.0f, -1.0f, 0.5f, -0.5f, 1e-30f, -1e-30f };
    uint32_t r = rnd();
    if ((r & 15u) == 0) return special[(r >> 4) % (sizeof special / sizeof special[0])];
    return (float)((int32_t)r) * 1e-9f;
}

static int32_t ref8(const int8_t *q, const int8_t *w, int n) {
    int32_t s = 0;
    for (int i = 0; i < n; i++) s += (int32_t)q[i] * (int32_t)w[i];
    return s;
}
static uint32_t ref16(const int16_t *q, const int16_t *w, int n) {
    uint32_t s = 0;
    for (int i = 0; i < n; i++) s += (uint32_t)((int32_t)q[i] * (int32_t)w[i]);
    return s;
}

static void ref_minmax_sse(const float *x, int n, float *mx, float *mn) {
    if (n <= 0) { *mx = *mn = 0.0f; return; }
    float a = x[0], b = x[0];
    for (int i = 1; i < n; i++) { a = sse_max(a, x[i]); b = sse_min(b, x[i]); }
    *mx = a; *mn = b;
}
static void ref_minmax_cmp(const float *x, int n, float *mx, float *mn) {
    if (n <= 0) { *mx = *mn = 0.0f; return; }
    float a = x[0], b = x[0];
    for (int i = 1; i < n; i++) { if (a <= x[i]) a = x[i]; if (x[i] <= b) b = x[i]; }
    *mx = a; *mn = b;
}
static float ref_quant8(const EvaLin *L, const float *x, int8_t *q, int16_t *q16) {
    float mx, mn;
    ref_minmax_sse(x, L->in, &mx, &mn);
    float am = fabsf(mn), m = (mx > am) ? mx : am, range = m * 4.0f;
    float inv = 127.5f / range, deq = range / 127.5f;
    for (int i = 0; i < L->in; i++) {
        float v = inv * x[i]; v = v + 128.5f;
        int t = (int)v;
        int8_t qv = (int8_t)(uint8_t)((unsigned)t + 0x80u);
        q[i] = qv; q16[i] = qv;
    }
    return deq;
}
static float ref_quant16(const EvaLin *L, const float *x, int16_t *q16) {
    float mx, mn;
    ref_minmax_cmp(x, L->in, &mx, &mn);
    float am = fabsf(mn);
    if (mx <= am) mx = am;
    float range = mx * 8.0f, inv = 32767.5f / range, deq = range / 32767.5f;
    for (int i = 0; i < L->in; i++) {
        float v = x[i] * inv; v = v + 32768.5f;
        q16[i] = (int16_t)(uint16_t)((unsigned)(int)v - 0x8000u);
    }
    return deq;
}

static const int lens[] = { 1, 2, 3, 4, 5, 7, 8, 9, 15, 16, 17, 31, 32, 33, 63, 64, 65, 127, 128, 129, 255, 256, 257, 631, 632, 633 };

static void test_dot(void) {
    enum { N = 1024 };
    static int8_t q8[N], w8[N];
    static int16_t q16[N], w16[N];
    for (int i = 0; i < N; i++) { q8[i] = (int8_t)rnd(); w8[i] = (int8_t)rnd(); q16[i] = (int16_t)rnd(); w16[i] = (int16_t)rnd(); }
    int all_lens[] = { 0, 1, 2, 3, 7, 8, 9, 15, 16, 17, 31, 32, 33, 63, 64, 65, 127, 128, 129, 631, 1023, 1024 };
    for (unsigned k = 0; k < sizeof all_lens / sizeof all_lens[0]; k++) {
        int n = all_lens[k];
        int32_t want8 = ref8(q8, w8, n);
        uint32_t want16 = ref16(q16, w16, n);
        assert(dot8(q8, w8, n) == want8);
        assert(dot16(q16, w16, n) == want16);
#if defined(EVA_HAVE_AVX2)
        if (have_avx2()) assert(dot16_avx2(q16, w16, n) == want16);
#endif
    }
    for (int i = 0; i < N; i++) { q16[i] = (i & 1) ? (int16_t)0x7fff : (int16_t)-0x8000; w16[i] = (i & 2) ? (int16_t)-0x8000 : (int16_t)0x7fff; }
    for (unsigned k = 0; k < sizeof all_lens / sizeof all_lens[0]; k++) {
        int n = all_lens[k];
        uint32_t want = ref16(q16, w16, n);
        assert(dot16(q16, w16, n) == want);
#if defined(EVA_HAVE_AVX2)
        if (have_avx2()) assert(dot16_avx2(q16, w16, n) == want);
#endif
    }
}

static void test_quant(void) {
    static float x[1024];
    enum { QN = 2048 };
    static int8_t qref[QN], qgot[QN];
    static int16_t q16ref[QN], q16got[QN];
    float dummy[1] = { 0.0f };
    float mx, mn;
    (void)qgot; (void)q16got; (void)dummy; (void)mx; (void)mn;
    for (int n = -2; n <= 0; n++) {
        mx = mn = 1.0f;
#if defined(EVA_HAVE_AVX2)
        quant_minmax_avx2(dummy, n, &mx, &mn); assert(mx == 0.0f && mn == 0.0f);
#endif
#if defined(EVA_HAVE_NEON_A64)
        quant_minmax_neon(dummy, n, &mx, &mn); assert(mx == 0.0f && mn == 0.0f);
#endif
    }
    for (unsigned k = 0; k < sizeof lens / sizeof lens[0]; k++) {
        int n = lens[k], inpad = (n + 63) & ~63;
        for (int frame = 0; frame < 5; frame++) {
            for (int i = 0; i < n; i++) {
                if (frame == 0) x[i] = randf();
                else if (frame == 1) x[i] = 0.0f;
                else if (frame == 2) x[i] = (i & 1) ? -0.0f : 0.0f;
                else if (frame == 3) x[i] = (i & 1) ? 3.25f : -3.25f;
                else if ((i % 7) == 0) x[i] = NAN;
                else if ((i % 7) == 1) x[i] = INFINITY;
                else if ((i % 7) == 2) x[i] = -INFINITY;
                else x[i] = randf();
            }
            float sm, sn, cm, cn;
            ref_minmax_sse(x, n, &sm, &sn);
            ref_minmax_cmp(x, n, &cm, &cn);
            if (frame < 4) {
#if defined(EVA_HAVE_AVX2)
                float am, an;
                quant_minmax_avx2(x, n, &am, &an);
                assert(feq(am, sm) && feq(an, sn));
#endif
#if defined(EVA_HAVE_NEON_A64)
                float bm, bn;
                quant_minmax_neon(x, n, &bm, &bn);
                assert(feq(bm, sm) && feq(bn, sn));
#endif
            }
            EvaLin L; memset(&L, 0, sizeof L); L.in = n; L.inpad = inpad;

            memset(qref, 0x11, sizeof qref); memset(q16ref, 0x22, sizeof q16ref);
            float dref = ref_quant8(&L, x, qref, q16ref);
            (void)dref;
#if defined(EVA_HAVE_AVX2)
            if (have_avx2()) {
                memset(qgot, 0xA5, sizeof qgot); memset(q16got, 0x5A, sizeof q16got);
                float dgot = lin8_quantize_avx2(&L, x, qgot, q16got);
                assert(feq(dgot, dref));
                assert(memcmp(qgot, qref, (size_t)n) == 0);
                assert(memcmp(q16got, q16ref, (size_t)n * sizeof(int16_t)) == 0);
                for (int i = n; i < inpad; i++) assert(qgot[i] == (int8_t)0xA5 && q16got[i] == (int16_t)0x5A5A);
            }
#endif
#if defined(EVA_HAVE_NEON_A64)
            {
                memset(qgot, 0xA5, sizeof qgot); memset(q16got, 0x5A, sizeof q16got);
                float dgot = lin8_quantize_neon(&L, x, qgot, q16got);
                assert(feq(dgot, dref));
                assert(memcmp(qgot, qref, (size_t)n) == 0);
                assert(memcmp(q16got, q16ref, (size_t)n * sizeof(int16_t)) == 0);
                for (int i = n; i < inpad; i++) assert(qgot[i] == (int8_t)0xA5 && q16got[i] == (int16_t)0x5A5A);
            }
#endif
            memset(q16ref, 0x22, sizeof q16ref);
            dref = ref_quant16(&L, x, q16ref);
#if defined(EVA_HAVE_AVX2)
            if (have_avx2()) {
                memset(q16got, 0x5A, sizeof q16got);
                float dgot = lin16_quantize_avx2(&L, x, q16got);
                assert(feq(dgot, dref));
                assert(memcmp(q16got, q16ref, (size_t)n * sizeof(int16_t)) == 0);
                for (int i = n; i < inpad; i++) assert(q16got[i] == (int16_t)0x5A5A);
            }
#endif
#if defined(EVA_HAVE_NEON_A64)
            {
                memset(q16got, 0x5A, sizeof q16got);
                float dgot = lin16_quantize_neon(&L, x, q16got);
                assert(feq(dgot, dref));
                assert(memcmp(q16got, q16ref, (size_t)n * sizeof(int16_t)) == 0);
                for (int i = n; i < inpad; i++) assert(q16got[i] == (int16_t)0x5A5A);
            }
#endif
        }
    }
}

static void test_mv(void) {
    static int16_t q16[512];
    static int8_t w8[16 * 520];
    static float y[16], want[16];
    (void)y; (void)want;
    static const int inps[] = { 0, 1, 2, 3, 5, 7, 8, 9, 15, 16, 17, 31, 32, 33, 47, 48, 63, 64, 65, 80, 96, 113 };
    for (unsigned k = 0; k < sizeof inps / sizeof inps[0]; k++) {
        int inpad = inps[k];
        for (int out = 0; out <= 9; out++) {
            int stride = inpad + 3;
            if (stride < 4) stride = 4;
            for (int i = 0; i < inpad && i < 512; i++) q16[i] = (int16_t)((int)(rnd() % 256u) - 128);
            memset(w8, 0, sizeof w8);
            for (int j = 0; j < out; j++) for (int i = 0; i < inpad; i++) w8[j * stride + i] = (int8_t)rnd();
            for (int j = 0; j < out; j++) {
                int32_t s = 0;
                for (int i = 0; i < inpad; i++) s += (int32_t)q16[i] * (int32_t)w8[j * stride + i];
                want[j] = (float)s;
            }
            for (int j = 0; j < 16; j++) y[j] = 1234.5f;
#if defined(EVA_HAVE_AVX2)
            if (have_avx2()) {
                lin8_mv4_avx2(q16, w8, stride, inpad, out, y);
                for (int j = 0; j < out; j++) assert(feq(y[j], want[j]));
                for (int j = out; j < 16; j++) assert(y[j] == 1234.5f);
            }
#endif
#if defined(EVA_HAVE_NEON_A64)
            for (int j = 0; j < 16; j++) y[j] = 1234.5f;
            lin8_mv4_neon(q16, w8, stride, inpad, out, y);
            for (int j = 0; j < out; j++) assert(feq(y[j], want[j]));
            for (int j = out; j < 16; j++) assert(y[j] == 1234.5f);
#endif
        }
    }
}

static void test_batch16(void) {
    static int16_t q[16 * 160], W[12 * 260];
    static float y[16 * 24], want[16 * 24];
    (void)y; (void)want;
    static const int ins[] = { 1, 2, 3, 7, 8, 9, 15, 16, 17, 23, 24, 25, 31, 32, 33, 47, 48, 49, 63, 64, 65, 79, 80 };
    for (int t = 0; t < 250; t++) {
        int in = ins[rnd() % (sizeof ins / sizeof ins[0])];
        int out = 1 + (int)(rnd() % 10u);
        int nr = 1 + (int)(rnd() % 16u);
        int qstride = in + 7, ystride = out + 5;
        int stride = ((in * 2 + 7) & ~1) + (int)((rnd() % 3u) * 2u);
        assert((size_t)out * (size_t)stride <= sizeof W);
        for (int i = 0; i < nr * qstride && i < (int)(sizeof q / sizeof q[0]); i++) q[i] = (int16_t)rnd();
        for (size_t i = 0; i < sizeof W / sizeof W[0]; i++) W[i] = (int16_t)rnd();
        for (int b = 0; b < nr; b++) for (int j = 0; j < out; j++) {
            const int16_t *w = (const int16_t *)((const uint8_t *)W + (size_t)j * (size_t)stride);
            want[(size_t)b * ystride + j] = (float)(int32_t)ref16(q + (size_t)b * qstride, w, in);
        }
        for (int i = 0; i < 16 * 24; i++) y[i] = -999.0f;
#if defined(EVA_HAVE_AVX2)
        if (have_avx2()) {
            lin16_mv_batch_avx2(q, qstride, W, stride, in, out, nr, y, ystride);
            for (int b = 0; b < nr; b++) for (int j = 0; j < out; j++)
                assert(feq(y[(size_t)b * ystride + j], want[(size_t)b * ystride + j]));
        }
#endif
#if defined(EVA_HAVE_NEON_A64)
        for (int i = 0; i < 16 * 24; i++) y[i] = -999.0f;
        lin16_mv_batch_neon(q, qstride, W, stride, in, out, nr, y, ystride);
        for (int b = 0; b < nr; b++) for (int j = 0; j < out; j++)
            assert(feq(y[(size_t)b * ystride + j], want[(size_t)b * ystride + j]));
#endif
    }
}

static void test_elem(void) {
    static float a[64], b[64], c[64], d[64], got[64], want[64];
    static const int nl[] = { 1, 2, 3, 4, 5, 7, 8, 9, 15, 16, 17, 31, 32, 33, 63 };
    for (unsigned k = 0; k < sizeof nl / sizeof nl[0]; k++) {
        int n = nl[k];
        for (int i = 0; i < n; i++) { a[i] = randf(); b[i] = randf(); c[i] = randf(); d[i] = randf(); }
        prep_arr(got, a, b, c, n);
        for (int i = 0; i < n; i++) want[i] = a[i] + b[i] * c[i];
        for (int i = 0; i < n; i++) assert(feq(got[i], want[i]));
        cell_update(got, a, b, c, d, n);
        for (int i = 0; i < n; i++) { float x = a[i] * b[i], y = c[i] * d[i]; want[i] = x + y; }
        for (int i = 0; i < n; i++) assert(feq(got[i], want[i]));
        gate_mul(got, a, b, n);
        for (int i = 0; i < n; i++) want[i] = a[i] * b[i];
        for (int i = 0; i < n; i++) assert(feq(got[i], want[i]));
    }
}

static void test_act(void) {
    static const struct { uint32_t in, th, sg; } fixed[] = {
        { 0x00000000u, 0x00000000u, 0x3f000000u }, { 0x80000000u, 0x80000000u, 0x3f000000u },
        { 0x3dcccccdu, 0x3dcc1ebcu, 0x3f066509u }, { 0xbdcccccdu, 0xbdcc1ebcu, 0x3ef335edu },
        { 0x3e800000u, 0x3e7acbf5u, 0x3f0feacdu }, { 0xbe800000u, 0xbe7acbf5u, 0x3ee02a67u },
        { 0x3f000000u, 0x3eec9a9fu, 0x3f1f597fu }, { 0xbf000000u, 0xbeec9a9fu, 0x3ec14d03u },
        { 0x3f400000u, 0x3f22991fu, 0x3f2ddea8u }, { 0xbf400000u, 0xbf22991fu, 0x3ea442b0u },
        { 0x3f666666u, 0x3f375f4cu, 0x3f3600c9u }, { 0xbf666666u, 0xbf375f4cu, 0x3e93fe6du },
        { 0x3f800000u, 0x3f42f7d6u, 0x3f3b26a8u }, { 0xbf800000u, 0xbf42f7d6u, 0x3e89b2b1u },
        { 0x3fc00000u, 0x3f67b7ccu, 0x3f514c8fu }, { 0xbfc00000u, 0xbf67b7ccu, 0x3e3acdc2u },
        { 0x40000000u, 0x3f76ca83u, 0x3f617beau }, { 0xc0000000u, 0xbf76ca83u, 0x3df420a9u },
        { 0x40a00000u, 0x3f7ffa0du, 0x3f7e4961u }, { 0xc0a00000u, 0xbf7ffa0du, 0x3bdb4fb4u },
        { 0x41200000u, 0x3f800000u, 0x3f7ffd06u }, { 0xc1200000u, 0xbf800000u, 0x383e6998u },
        { 0x41a00000u, 0x3f800000u, 0x3f800000u }, { 0xc1a00000u, 0xbf800000u, 0x310da433u },
        { 0x42a00000u, 0x3f800000u, 0x3f800000u }, { 0xc2a00000u, 0xbf800000u, 0x05bfecbau },
        { 0x322bcc77u, 0x322bcc77u, 0x3f000000u }, { 0xb22bcc77u, 0xb22bcc77u, 0x3f000000u },
        { 0x3e99999au, 0x3e9526edu, 0x3f130eaau }, { 0x3f333333u, 0x3f1ab7d8u, 0x3f2b0e5au },
        { 0x1e3ce508u, 0x1e3ce508u, 0x3f000000u }, { 0x9e3ce508u, 0x9e3ce508u, 0x3f000000u }
    };
    /* Groups of 8 values inside the fast-path range, so both AVX2 (8 lanes) and NEON (4 lanes) run. */
    static const int groups[][8] = {
        { 2, 3, 4, 5, 6, 7, 8, 9 }, { 10, 11, 12, 13, 14, 15, 16, 17 },
        { 18, 19, 20, 21, 28, 29, 22, 23 }
    };
    float src[16], dst[16];
    for (unsigned g = 0; g < sizeof groups / sizeof groups[0]; g++) {
        for (int i = 0; i < 8; i++) src[i] = fbits(fixed[groups[g][i]].in);
        tanh_fwd_to(dst, src, 8);
        for (int i = 0; i < 8; i++) assert(bits(dst[i]) == fixed[groups[g][i]].th);
        memcpy(dst, src, sizeof src);
        sigm_fwd(dst, 8);
        for (int i = 0; i < 8; i++) assert(bits(dst[i]) == fixed[groups[g][i]].sg);
    }
    /* Every activation edge value, including tiny/huge, must match the scalar glibc tanhf path. */
    for (unsigned i = 0; i < sizeof fixed / sizeof fixed[0]; i++)
        assert(bits(eva_tanhf_scalar(fbits(fixed[i].in))) == fixed[i].th);
    /* Zero, tiny and huge values use the scalar fallback; compare with the platform libm. */
    static const int fallback[] = { 0, 1, 24, 25, 26, 27, 30, 31 };
    for (int i = 0; i < 8; i++) src[i] = fbits(fixed[fallback[i]].in);
    tanh_fwd_to(dst, src, 8);
    for (int i = 0; i < 8; i++) assert(feq(dst[i], tanhf(src[i])));
    memcpy(dst, src, sizeof src);
    sigm_fwd(dst, 8);
    for (int i = 0; i < 8; i++) assert(feq(dst[i], sigm(src[i])));
#if defined(__GLIBC__)
    /* The fast paths reproduce glibc 2.39 tanhf/expf. Other glibc versions changed libm
     * by an ULP or two (as did musl), so compare those with a small ULP allowance while
     * still requiring the SIMD fast path to match the scalar path bit for bit. */
#if defined(__GLIBC__) && __GLIBC__ == 2 && __GLIBC_MINOR__ == 39
    const int libm_exact = 1;
#else
    const int libm_exact = 0;
#endif
    for (int t = 0; t < 20000; t++) {
        int n = 1 + (int)(rnd() % 16u);
        for (int i = 0; i < n; i++) {
            uint32_t r = rnd();
            if ((r & 31u) == 0) src[i] = fbits(0x7fc00000u);
            else if ((r & 31u) == 1) src[i] = fbits(0x7f800000u);
            else src[i] = randf();
        }
        tanh_fwd_to(dst, src, n);
        for (int i = 0; i < n; i++) {
            assert(bits(dst[i]) == bits(eva_tanhf_scalar(src[i])));
            if (libm_exact) assert(bits(dst[i]) == bits(tanhf(src[i])));
            else assert(ulp_close(dst[i], tanhf(src[i]), 4));
        }
        memcpy(dst, src, sizeof(float) * (size_t)n);
        sigm_fwd(dst, n);
        for (int i = 0; i < n; i++) {
            if (libm_exact) assert(feq(dst[i], sigm(src[i])));
            else assert(ulp_close(dst[i], sigm(src[i]), 4));
        }
    }
#else
    (void)rnd;
#endif
}
static void put32(unsigned char *b, size_t off, uint32_t v) {
    b[off] = (unsigned char)v; b[off + 1] = (unsigned char)(v >> 8);
    b[off + 2] = (unsigned char)(v >> 16); b[off + 3] = (unsigned char)(v >> 24);
}
static void put16(unsigned char *b, size_t off, uint16_t v) {
    b[off] = (unsigned char)v; b[off + 1] = (unsigned char)(v >> 8);
}
static void putf(unsigned char *b, size_t off, float f) { uint32_t u; memcpy(&u, &f, 4); put32(b, off, u); }

/* Tiny valid feed-forward network with two scaling layers: 2 inputs, 2 outputs. */
static size_t build_scaling_net(unsigned char *b, size_t cap) {
    memset(b, 0, cap);
    const size_t t = 0x38, lo0 = 0x48, layer_size = 0x70, lo1 = lo0 + layer_size;
    put32(b, 0x10, 3); put32(b, 0x14, 0x30); put32(b, 0x18, (uint32_t)t);
    put32(b, 0x30, 2); put32(b, 0x34, 2);
    put32(b, t, 2); put32(b, t + 4, (uint32_t)(lo0 - t)); put32(b, t + 8, (uint32_t)(lo1 - t));
    size_t los[2] = { lo0, lo1 };
    float sc[2][2] = { { 1.5f, -0.5f }, { 0.25f, -1.0f } };
    float bi[2][2] = { { 0.5f, 2.0f }, { -0.25f, 0.75f } };
    for (int k = 0; k < 2; k++) {
        size_t o = los[k];
        put32(b, o, 2); put32(b, o + 4, 2); put32(b, o + 8, EVA_ACT_NOOP); put32(b, o + 0xc, EVA_LIN_SCALING);
        put16(b, o + 0x10, 0); put32(b, o + 0x14, 8); put32(b, o + 0x18, 0); put32(b, o + 0x20, 0);
        for (int j = 0; j < 2; j++) { putf(b, o + 0x28 + (size_t)j * 4, bi[k][j]); putf(b, o + 0x28 + 8 + (size_t)j * 4, sc[k][j]); }
    }
    return lo1 + layer_size;
}

static void write_tmp(const char *path, const unsigned char *b, size_t n) {
    FILE *f = fopen(path, "wb");
    assert(f != NULL);
    assert(fwrite(b, 1, n, f) == n);
    assert(fclose(f) == 0);
}

static EvaNet *load_buf(const unsigned char *b, size_t n) {
    char path[] = "/tmp/eva_test_XXXXXX";
    int fd = mkstemp(path);
    assert(fd >= 0);
    close(fd);
    write_tmp(path, b, n);
    char err[256] = { 0 };
    EvaNet *net = eva_net_load(path, err, sizeof err);
    unlink(path);
    return net;
}

static void test_loader(void) {
    static unsigned char base[0x800], buf[0x800];
    size_t blen = build_scaling_net(base, sizeof base);
    char path[] = "/tmp/eva_test_XXXXXX";
    int fd = mkstemp(path); assert(fd >= 0); close(fd);
    write_tmp(path, base, blen);
    char err[128] = { 0 };
    EvaNet *net = eva_net_load(path, err, sizeof err);
    assert(net != NULL);
    assert(net->in == 2 && net->out == 2 && net->nlayers == 2);
    unlink(path);
    eva_net_free(net);
    assert(eva_net_load((const char *)0, err, sizeof err) == NULL && err[0]);
    assert(eva_net_load("/nonexistent/eva.tdat", err, sizeof err) == NULL && err[0]);
    memset(buf, 0, sizeof buf);
    assert(load_buf(buf, 0) == NULL);
    assert(load_buf(buf, 0x20) == NULL);
    memcpy(buf, base, blen); put32(buf, 0x10, 4); assert(load_buf(buf, blen) == NULL);
    memcpy(buf, base, blen); put32(buf, 0x14, (uint32_t)blen); assert(load_buf(buf, blen) == NULL);
    memcpy(buf, base, blen); put32(buf, 0x14, 0xfffffff0u); assert(load_buf(buf, blen) == NULL);
    memcpy(buf, base, blen); put32(buf, 0x30, 0); assert(load_buf(buf, blen) == NULL);
    memcpy(buf, base, blen); put32(buf, 0x34, 0); assert(load_buf(buf, blen) == NULL);
    memcpy(buf, base, blen); put32(buf, 0x30, 0xffffffffu); assert(load_buf(buf, blen) == NULL);
    memcpy(buf, base, blen); put32(buf, 0x18, (uint32_t)blen); assert(load_buf(buf, blen) == NULL);
    memcpy(buf, base, blen); put32(buf, 0x18, 0xfffffff0u); assert(load_buf(buf, blen) == NULL);
    memcpy(buf, base, blen); put32(buf, 0x38, 0); assert(load_buf(buf, blen) == NULL);
    memcpy(buf, base, blen); put32(buf, 0x38, 0xffffffffu); assert(load_buf(buf, blen) == NULL);
    memcpy(buf, base, blen); put32(buf, 0x38, 0x10000u); assert(load_buf(buf, blen) == NULL);
    memcpy(buf, base, blen); put32(buf, 0x3c, 0xffffffffu); assert(load_buf(buf, blen) == NULL);
    memcpy(buf, base, blen); put32(buf, 0x3c, (uint32_t)(blen - 0x48)); assert(load_buf(buf, blen) == NULL);
    memcpy(buf, base, blen); put32(buf, 0x48, 0); assert(load_buf(buf, blen) == NULL);
    memcpy(buf, base, blen); put32(buf, 0x48 + 4, 0xffffffffu); assert(load_buf(buf, blen) == NULL);
    memcpy(buf, base, blen); put32(buf, 0x48 + 8, 99); assert(load_buf(buf, blen) == NULL);
    memcpy(buf, base, blen); put32(buf, 0x48 + 0xc, 99); assert(load_buf(buf, blen) == NULL);
    memcpy(buf, base, blen); put32(buf, 0x48 + 0x14, 0xffffffffu); assert(load_buf(buf, blen) == NULL);
    memcpy(buf, base, blen); put32(buf, 0x48 + 0x18, 0xffffffffu); assert(load_buf(buf, blen) == NULL);
    memcpy(buf, base, blen); put32(buf, 0x48 + 0x0c, EVA_LIN_INT8); put16(buf, 0x48 + 0x10, 4);
    assert(load_buf(buf, blen) == NULL);
    memcpy(buf, base, blen); put32(buf, 0x48 + 0x0c, EVA_LIN_INT8); put16(buf, 0x48 + 0x10, 64);
    put32(buf, 0x48 + 0x20, 0xffffffffu); assert(load_buf(buf, blen) == NULL);
    memcpy(buf, base, blen); put32(buf, 0x48 + 8, 0x101u); assert(load_buf(buf, blen) == NULL);
    /* Truncated layer header (less than 0x70 bytes remains). */
    assert(load_buf(base, 0x48 + 0x6f) == NULL);
    /* LSTM with plausible dimensions but bad offsets must also fail without touching memory. */
    memset(buf, 0, sizeof buf);
    put32(buf, 0x10, 3); put32(buf, 0x14, 0x30); put32(buf, 0x18, 0x38);
    put32(buf, 0x30, 2); put32(buf, 0x34, 2);
    put32(buf, 0x38, 1); put32(buf, 0x3c, 0x10);
    size_t lo = 0x48;
    put32(buf, lo, 2); put32(buf, lo + 4, 2); put32(buf, lo + 8, 0x101);
    put16(buf, lo + 0xe, 1); put16(buf, lo + 0x10, 1); put16(buf, lo + 0x12, 4); put16(buf, lo + 0x14, 4);
    put16(buf, lo + 0x54, 64); put16(buf, lo + 0x56, 64); put16(buf, lo + 0x5c, 64);
    put32(buf, lo + 0x60, 0x100); put32(buf, lo + 0x64, 0x104); put32(buf, lo + 0x68, 0x108);
    put32(buf, lo + 0x50, 0xffffffffu);   /* U weights outside the layer */
    assert(load_buf(buf, lo + 0x200) == NULL);
    put32(buf, lo + 0x50, 0); put32(buf, lo + 0x60, 0x200);   /* peephole outside the layer */
    assert(load_buf(buf, lo + 0x200) == NULL);
    EvaNet *sane = load_buf(base, blen);
    assert(sane != NULL);
    eva_net_free(sane);
}

static void test_pool(void) {
    static unsigned char buf[0x800];
    size_t len = build_scaling_net(buf, sizeof buf);
    char path[] = "/tmp/eva_test_XXXXXX";
    int fd = mkstemp(path); assert(fd >= 0); close(fd);
    write_tmp(path, buf, len);
    char err[128];
    for (int rep = 0; rep < 5; rep++) {
        EvaNet *n = eva_net_load(path, err, sizeof err);
        assert(n != NULL);
        static float X[128 * 3], Y[128 * 5];
        for (int i = 0; i < 128 * 3; i++) X[i] = (float)((int)(rnd() % 2000u) - 1000) * 0.001f;
        int rows_list[] = { 0, 1, 2, 15, 16, 17, 31, 32, 33, 47, 64, 100 };
        for (unsigned r = 0; r < sizeof rows_list / sizeof rows_list[0]; r++) {
            int rows = rows_list[r];
            for (int i = 0; i < 128 * 5; i++) Y[i] = -12345.0f;
            eva_net_forward_batch(n, X, rows, 3, Y, 5);
            for (int b = 0; b < rows; b++) {
                const float *yr = eva_net_forward(n, X + (size_t)b * 3);
                assert(yr != NULL);
                for (int j = 0; j < 2; j++) assert(feq(Y[(size_t)b * 5 + j], yr[j]));
                for (int j = 2; j < 5; j++) assert(Y[(size_t)b * 5 + j] == -12345.0f);
            }
        }
        eva_net_forward_batch(n, X, 0, 3, Y, 5);
        assert(eva_net_forward((EvaNet *)0, X) == NULL);
        eva_net_reset((EvaNet *)0);
        eva_net_free(n);
    }
    unlink(path);
    eva_net_free((EvaNet *)0);
    eva_net_forward_batch((EvaNet *)0, (const float *)0, 1, 1, (float *)0, 1);
}

int main(void) {
    test_dot();
    test_quant();
    test_mv();
    test_batch16();
    test_elem();
    test_act();
    test_loader();
    test_pool();
    puts("eva_dot_host_test: ok");
    return 0;
}
