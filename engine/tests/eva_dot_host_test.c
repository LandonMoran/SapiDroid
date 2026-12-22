#define _POSIX_C_SOURCE 200809L
/* Regression test: the SIMD integer dot products in eva_nn.c must return exactly the scalar sum
 * (integer addition is associative; int16 products wrap modulo 2^32 the same way).
 * Build: cc -std=c99 -O2 -Iengine engine/tests/eva_dot_host_test.c -lm
 */
#include <assert.h>
#include "../eva_nn.c"

static int32_t ref8(const int8_t *q, const int8_t *w, int n)
{
    int32_t s = 0;
    for (int i = 0; i < n; i++) s += (int32_t)q[i] * (int32_t)w[i];
    return s;
}

static uint32_t ref16(const int16_t *q, const int16_t *w, int n)
{
    uint32_t s = 0;
    for (int i = 0; i < n; i++) s += (uint32_t)((int32_t)q[i] * (int32_t)w[i]);
    return s;
}

int main(void)
{
    enum { N = 1024 };
    static int8_t q8[N], w8[N];
    static int16_t q16[N], w16[N];
    uint32_t seed = 12345;
    int lens[] = { 1, 8, 16, 17, 31, 32, 33, 64, 631, 1023 };
    for (int i = 0; i < N; i++) {
        seed = seed * 1103515245u + 12345u;
        q8[i] = (int8_t)(seed >> 16);
        seed = seed * 1103515245u + 12345u;
        w8[i] = (int8_t)(seed >> 16);
        seed = seed * 1103515245u + 12345u;
        q16[i] = (int16_t)(seed >> 12);
        seed = seed * 1103515245u + 12345u;
        w16[i] = (int16_t)(seed >> 12);
    }
    for (unsigned k = 0; k < sizeof lens / sizeof lens[0]; k++) {
        int n = lens[k];
        int32_t want8 = ref8(q8, w8, n);
        uint32_t want16 = ref16(q16, w16, n);
        assert(dot8(q8, (const int16_t *)0, w8, n) == want8);   /* scalar/SSE2/NEON fallback path */
        assert(dot16(q16, w16, n) == want16);
#if defined(EVA_HAVE_AVX2)
        if (have_avx2()) {
            static int16_t q16x[N];
            for (int i = 0; i < n; i++) q16x[i] = q8[i];
            assert(dot8_avx2(q16x, w8, n) == want8);
            assert(dot16_avx2(q16, w16, n) == want16);
        }
#endif
    }
    (void)dot8_avx2;
    (void)dot16_avx2;
    puts("eva_dot_host_test: ok");
    return 0;
}
