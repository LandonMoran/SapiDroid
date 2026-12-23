/* Check the Anna WMAV SIMD math kernels against the scalar reference, including tails and edge lanes. */
#include "../../main/cpp/anna/anna_dec_wmav.c"
#include <assert.h>
#include <stdio.h>

static int samef(float a, float b) { return f2u(a) == f2u(b); }
static unsigned rnd_state = 0x12345678u;
static unsigned rnd32(void) { rnd_state = rnd_state * 1103515245u + 12345u; return rnd_state; }
static float rndf(void) { return u2f((rnd32() & 0x00ffffffu) | 0x3f000000u); }

static void check_log_simd(const float *B, float *L)
{
    for (int i = 1; i < 64; i++) {
        float m2 = B[2 * i + 1] * B[2 * i + 1] + B[2 * i] * B[2 * i];
        float want = m2 != 0.0f ? wv_logf(m2) : -30.0f;
        if (!samef(L[i], want)) { fprintf(stderr, "log mismatch at %d: %08x %08x\n", i, f2u(L[i]), f2u(want)); abort(); }
    }
}

static void check_cos_simd(const float *lsp, const float *c1, const float *c2)
{
    for (int i = 0; i < 8; i++) {
        float w1 = wv_cosf(lsp[2 * i] * 0x1.921fb6p+2f), w2 = wv_cosf(lsp[2 * i + 1] * 0x1.921fb6p+2f);
        if (!samef(c1[i], w1) || !samef(c2[i], w2)) { fprintf(stderr, "cos mismatch at %d\n", i); abort(); }
    }
}

static void check_pow_simd(float *L0, int n, float mn, float range, float scale, float y)
{
    float L[80], S[80], ssum = 0.0f, asum = 0.0f;
    for (int i = 0; i < n; i++) { L[i] = L0[i]; S[i] = L0[i]; }
#ifdef ANNA_AVX2
    if (anna_have_avx2())
        wv_powf_bins_avx2(L, n, mn, range, scale, y, &asum);
    else
#endif
#ifdef ANNA_NEON
        wv_powf_bins_neon(L, n, mn, range, scale, y, &asum);
#else
        { }
#endif
    for (int i = 0; i < n; i++) {
        float x = (S[i] - mn) / range + 0x1.99999ap-4f;
        float r = wv_powf(x, y) * scale;
        S[i] = r; ssum = r + ssum;
    }
    for (int i = 0; i < n; i++)
        if (!samef(L[i], S[i])) { fprintf(stderr, "pow mismatch n=%d i=%d: %08x %08x\n", n, i, f2u(L[i]), f2u(S[i])); abort(); }
#if defined(ANNA_AVX2) || defined(ANNA_NEON)
    if (!samef(asum, ssum)) { fprintf(stderr, "pow sum mismatch n=%d\n", n); abort(); }
#else
    (void)asum;
#endif
}

static void check_exp_simd(const float *L0, int adjust, float mn2)
{
    float L[65], S[65], B[130], BS[130];
    for (int i = 0; i < 65; i++) { L[i] = L0[i]; S[i] = L0[i]; }
    for (int i = 0; i < 130; i++) { B[i] = 0.0f; BS[i] = 0.0f; }
#ifdef ANNA_AVX2
    if (anna_have_avx2())
        wv_expf_bins_avx2(L, B, adjust, mn2);
    else
#endif
#ifdef ANNA_NEON
        wv_expf_bins_neon(L, B, adjust, mn2);
#else
        { }
#endif
    for (int i = 0; i < 65; i++) {
        if (adjust) S[i] = (S[i] - mn2) + 0.75f;
        BS[2 * i] = wv_expf(S[i]);
        BS[2 * i + 1] = 0.0f;
    }
    for (int i = 0; i < 65; i++) {
        if (!samef(B[2 * i], BS[2 * i]) || !samef(B[2 * i + 1], 0.0f)) {
            fprintf(stderr, "exp mismatch i=%d: %08x %08x\n", i, f2u(B[2 * i]), f2u(BS[2 * i])); abort();
        }
        if (adjust && !samef(L[i], S[i])) { fprintf(stderr, "exp L mismatch i=%d\n", i); abort(); }
    }
}


/* Scalar reference for synth16 / fir16 (the original scalar loops). */
static void ref_synth16(float *y, const float *x, const float *a, float *mem, int n)
{
    int i, j, l, k;
    const double A = a[0], B = a[1], C = a[2];
    for (i = 0; i < 16; i++) y[-1 - i] = mem[i];
    for (j = 0; j < n; j += 4) {
        float s[4];
        double ym1 = y[j - 1], ym2 = y[j - 2], ym3 = y[j - 3];
        double T1, U, V, Y0, W1, W2, Y1, Y2, X;
        for (l = 0; l < 4; l++) {
            float acc = x[j + l];
            for (k = 16; k >= 4; k--) acc = acc - y[j + l - k] * a[k - 1];
            s[l] = acc;
        }
        T1 = ym2 * C + ym1 * B;
        U = ym3 * C + ym2 * B;
        V = U + ym1 * A;
        Y0 = (double)s[0] - V;
        W1 = (double)s[1] - T1;
        W2 = (double)s[2] - ym1 * C;
        y[j] = (float)Y0;
        Y1 = W1 - Y0 * A;
        y[j + 1] = (float)Y1;
        W2 = W2 - (double)y[j] * B;
        Y2 = W2 - Y1 * A;
        y[j + 2] = (float)Y2;
        X = (double)s[3] - Y2 * A;
        X = X - (double)y[j + 1] * B;
        X = X - (double)y[j] * C;
        y[j + 3] = (float)X;
    }
    for (i = 0; i < 16; i++) mem[i] = y[n - 1 - i];
}

static void ref_fir16(float *out, const float *in, const float *h, float *mem, int n)
{
    float t[16 + WV_FRAME];
    int i, j, k;
    for (i = 0; i < 16; i++) t[i] = mem[15 - i];
    memcpy(t + 16, in, sizeof(float) * (size_t)n);
    for (j = 0; j < n; j += 4) {
        float a0 = t[16 + j], a1 = t[17 + j], a2 = t[18 + j], a3 = t[19 + j];
        for (k = 15; k >= 0; k--) {
            float hk = h[k];
            a0 = a0 + t[15 + j - k] * hk;
            a1 = a1 + t[16 + j - k] * hk;
            a2 = a2 + t[17 + j - k] * hk;
            a3 = a3 + t[18 + j - k] * hk;
        }
        out[j] = a0; out[j + 1] = a1; out[j + 2] = a2; out[j + 3] = a3;
    }
    for (i = 0; i < 16; i++) mem[i] = t[16 + n - 1 - i];
}

static void check_synth_fir(void)
{
    for (int it = 0; it < 300; it++) {
        int n = WV_FRAME, i;
        float a[16], h[16], in[WV_FRAME], y1[16 + WV_FRAME + 16], y2[16 + WV_FRAME + 16];
        float o1[WV_FRAME], o2[WV_FRAME], m1[16], m2[16];
        for (i = 0; i < 16; i++) { a[i] = rndf() * 0.05f - 0.02f; h[i] = rndf() * 0.25f - 0.125f; m1[i] = m2[i] = rndf() - 1.0f; }
        for (i = 0; i < WV_FRAME; i++) in[i] = (rndf() - 1.0f) * 1000.0f;
        for (i = 0; i < 16; i++) { y1[i] = y2[i] = m1[i]; }
        ref_synth16(y1 + 16, in, a, m1, n);
        synth16(y2 + 16, in, a, m2, n);
        for (i = 0; i < n; i++) if (!samef(y1[16 + i], y2[16 + i])) { fprintf(stderr, "synth16 mismatch it=%d i=%d\n", it, i); abort(); }
        for (i = 0; i < 16; i++) if (!samef(m1[i], m2[i])) { fprintf(stderr, "synth16 mem mismatch\n"); abort(); }
        ref_fir16(o1, in, h, m1, n);
        fir16(o2, in, h, m2, n);
        for (i = 0; i < n; i++) if (!samef(o1[i], o2[i])) { fprintf(stderr, "fir16 mismatch it=%d i=%d\n", it, i); abort(); }
        for (i = 0; i < 16; i++) if (!samef(m1[i], m2[i])) { fprintf(stderr, "fir16 mem mismatch\n"); abort(); }
    }
}

int main(void)
{
    float B[130], L[65], lsp[16], c1[8], c2[8], buf[80];
    for (int it = 0; it < 4000; it++) {
        for (int i = 0; i < 130; i++) B[i] = (rnd32() % 11 == 0) ? 0.0f : rndf() * (float)((rnd32() & 3) + 1);
        for (int i = 0; i < 65; i++) L[i] = 0.0f;
#ifdef ANNA_AVX2
        if (anna_have_avx2()) wv_logf_bins_avx2(B, L);
        else
#endif
#ifdef ANNA_NEON
        wv_logf_bins_neon(B, L);
#endif
#if defined(ANNA_AVX2) || defined(ANNA_NEON)
        check_log_simd(B, L);
#endif
        for (int i = 0; i < 16; i++) {
            unsigned pick = rnd32() % 10;
            if (pick == 0) lsp[i] = 0.0f;
            else if (pick == 1) lsp[i] = 0x1p-140f;
            else if (pick == 2) lsp[i] = -rndf() * 0.05f;
            else if (pick == 3) lsp[i] = 0.5f;
            else lsp[i] = rndf() * 0.25f;
        }
#ifdef ANNA_AVX2
        if (anna_have_avx2()) wv_cosf_pair_avx2(lsp, c1, c2);
        else
#endif
#ifdef ANNA_NEON
        wv_cosf_pair_neon(lsp, c1, c2);
#endif
#if defined(ANNA_AVX2) || defined(ANNA_NEON)
        check_cos_simd(lsp, c1, c2);
#endif
        int n = 1 + (int)(rnd32() % 80);
        for (int i = 0; i < n; i++) {
            unsigned pick = rnd32() % 16;
            if (pick == 0) buf[i] = -30.0f;
            else if (pick == 1) buf[i] = 0.0f;
            else if (pick == 2) buf[i] = 1.0f;
            else buf[i] = (rndf() * 60.0f) - 30.0f;
        }
        check_pow_simd(buf, n, -30.0f, 30.0f, 0.5f, 0.2f);
        for (int i = 0; i < 65; i++) {
            unsigned pick = rnd32() % 16;
            if (pick == 0) L[i] = 0.0f;
            else if (pick == 1) L[i] = -30.0f;
            else if (pick == 2) L[i] = 5.0f;
            else if (pick == 3) L[i] = -0x1p-140f;
            else L[i] = (rndf() * 50.0f) - 30.0f;
        }
        check_exp_simd(L, it & 1, 0.75f);
    }
    check_synth_fir();
    return 0;
}
