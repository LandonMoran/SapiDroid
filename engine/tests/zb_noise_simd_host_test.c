/* Exactness check for the fixed-point OneCore excitation noise SIMD kernel (zb_vocoder_int.c).
 * Runs the SIMD implementation against the scalar expression for random samples, both divisors,
 * voiced/unvoiced combinations and tail lengths. */
#include "../zb_vocoder_int.c"
#include <stdio.h>

static unsigned rs = 0x9e3779b9u;
static unsigned rnd(void) { rs = rs * 1664525u + 1013904223u; return rs; }

static int run_case(int sh, int add2, int g, int n)
{
    short noise[160];
    int32_t o[160], ref[160];
    for (int i = 0; i < 160; i++) { noise[i] = (short)rnd(); o[i] = ref[i] = (int32_t)(rnd() % 20001) - 10000; }
    for (int i = 0; i < n; i++) {
        int32_t v = (g * (int32_t)noise[i]) / (1 << sh);
        ref[i] = add2 ? v + ref[i] * 2 : v;
    }
    iexc_noise_add(o, noise, n, g, sh, add2);
    for (int i = 0; i < n; i++)
        if (o[i] != ref[i]) {
            fprintf(stderr, "noise mismatch sh=%d add2=%d g=%d n=%d i=%d: %ld %ld\n",
                    sh, add2, g, n, i, (long)o[i], (long)ref[i]);
            return 1;
        }
    return 0;
}

int main(void)
{
    static const int lens[] = {1, 2, 3, 4, 5, 7, 8, 39, 40, 41, 63, 79, 80, 81, 97};
    static const int gs[] = {-32768, -30000, -16384, -1, 0, 1, 777, 16384, 24576, 32767};
    for (unsigned li = 0; li < sizeof lens / sizeof lens[0]; li++)
        for (unsigned gi = 0; gi < sizeof gs / sizeof gs[0]; gi++)
            for (int add2 = 0; add2 < 2; add2++)
                for (int sh = 13; sh <= 14; sh++)
                    if (run_case(sh, add2, gs[gi], lens[li])) return 1;
    printf("zb_noise_simd_host_test: ok\n");
    return 0;
}
