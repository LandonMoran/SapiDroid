/* onecore_audit_test - malformed OneCore voice files must be rejected and WAV write errors reported. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include "zb.h"
#include "zb_internal.h"

static void put32(uint8_t *b, size_t off, uint32_t v)
{
    b[off] = (uint8_t)v; b[off + 1] = (uint8_t)(v >> 8);
    b[off + 2] = (uint8_t)(v >> 16); b[off + 3] = (uint8_t)(v >> 24);
}

/* One model blob with a valid minimal tree and pool.  Returns bytes used. */
static size_t emit_model(uint8_t *b, size_t base, int type, int nwin, int winw, int dim0)
{
    size_t q;
    put32(b, base + 0, (uint32_t)type);
    put32(b, base + 12, 0);
    put32(b, base + 16, 1);          /* nstate */
    put32(b, base + 20, 1);          /* nstream */
    put32(b, base + 24, (uint32_t)dim0);
    put32(b, base + 28, 1);
    q = base + 48;
    put32(b, q, (uint32_t)nwin); q += 4;
    for (int j = 0; j < nwin; j++) {
        put32(b, q, (uint32_t)winw); q += 4;
        for (int c = 0; c < winw; c++) put32(b, q + 4 * (size_t)c, 0);
        q += 4 * (size_t)winw;
    }
    q += 40;                         /* tail[10] */
    put32(b, q, 0); q += 4;          /* generation blob size 0 */
    {
        size_t treeoff = q - base, pooloff = treeoff + 20;
        put32(b, base + 32, (uint32_t)treeoff);
        put32(b, base + 40, (uint32_t)pooloff);
        put32(b, base + 44, 0);
        put32(b, q, 1);              /* ntree */
        put32(b, q + 4, 1);          /* nstate */
        put32(b, q + 8, 0x7fffffff);
        put32(b, q + 12, 0);         /* subtree offset */
        memset(b + q + 20, 0, 4);
        return treeoff + 24;
    }
}

static size_t build_apm(uint8_t *b, size_t cap, int nwin, int winw, int streamdim0,
                        uint32_t rate, uint32_t bits, uint32_t shift, int with_lsf)
{
    size_t qoff = 0x58, moff, soff, q, m0, m1 = 0, n0, n1 = 0, dirsize;
    int nmod = with_lsf ? 2 : 1;
    memset(b, 0, cap);
    memcpy(b, "APM ", 4);
    put32(b, 0x18, 3);
    put32(b, 0x28, rate);
    put32(b, 0x2c, bits);
    put32(b, 0x30, shift);
    put32(b, 0x34, (uint32_t)qoff);
    put32(b, 0x50, 0);
    q = qoff;
    put32(b, q, 0); q += 4;          /* named */
    put32(b, q, 0); q += 4;          /* nf */
    put32(b, q, 1); q += 4;          /* nq */
    put32(b, q, 0); put32(b, q + 4, 0); put32(b, q + 8, 1); put32(b, q + 12, 0); q += 16;
    moff = q;
    dirsize = 4 + 8 * (size_t)nmod;
    m0 = moff + dirsize;
    if (with_lsf) {
        n0 = emit_model(b, m0, ZB_M_LSF, nwin, winw, streamdim0);
        m1 = m0 + n0;
        n1 = emit_model(b, m1, ZB_M_DUR, 0, 0, 5);
    } else {
        n0 = emit_model(b, m0, ZB_M_DUR, nwin, winw, streamdim0);
    }
    q = moff;
    put32(b, q, (uint32_t)nmod); q += 4;
    put32(b, q, (uint32_t)(m0 - moff)); q += 8;
    if (with_lsf) { put32(b, q, (uint32_t)(m1 - moff)); q += 8; }
    soff = moff + dirsize + n0 + n1;
    put32(b, 0x3c, (uint32_t)moff);
    put32(b, 0x44, (uint32_t)soff);
    put32(b, 0x48, 2);
    b[soff] = b[soff + 1] = 0;
    return soff + 2;
}

static int load_bad(const char *path, uint8_t *b, size_t n, int nwin, int winw, int dim0,
                    uint32_t rate, uint32_t bits, uint32_t shift, int with_lsf)
{
    ZbVoice v;
    char err[128];
    int rc;
    n = build_apm(b, n, nwin, winw, dim0, rate, bits, shift, with_lsf);
    FILE *f = fopen(path, "wb");
    if (!f) return -2;
    if (fwrite(b, 1, n, f) != n || fclose(f)) return -2;
    memset(&v, 0, sizeof v);
    rc = zb_apm_load(&v, path, err, sizeof err);
    for (int i = 0; i < v.nq; i++) free(v.q ? v.q[i].val : NULL);
    free(v.q);
    for (int i = 0; i < v.nmodel; i++) { free(v.model[i].treeid); free(v.model[i].suboff); }
    zb_apm_unload(&v);
    unlink(path);
    return rc;
}

int main(void)
{
    uint8_t *b = (uint8_t *)calloc(1, 4096);
    char path[256], ini[256];
    int bad = 0;
    if (!b) return 2;
    snprintf(path, sizeof path, "/tmp/onecore_audit_%ld", (long)getpid());

    /* A valid minimal APM must still load. */
    if (load_bad(path, b, 4096, 0, 0, 5, 16000, 16, 80, 0) != 0) {
        fprintf(stderr, "valid minimal APM rejected\n"); bad = 1;
    }
    /* nwin and window width beyond the fixed arrays must be rejected. */
    if (load_bad(path, b, 4096, 4, 3, 5, 16000, 16, 80, 0) == 0) {
        fprintf(stderr, "APM with nwin=4 accepted\n"); bad = 1;
    }
    if (load_bad(path, b, 4096, 1, 6, 5, 16000, 16, 80, 0) == 0) {
        fprintf(stderr, "APM with window width 6 accepted\n"); bad = 1;
    }
    /* An LSF model whose stream 0 is not 3*P (P = LSF order + 1) is invalid. */
    if (load_bad(path, b, 4096, 0, 0, 0, 16000, 16, 80, 1) == 0) {
        fprintf(stderr, "APM with LSF streamdim[0]=0 accepted\n"); bad = 1;
    }
    /* Header sample rate, bit width and shift must be sane. */
    if (load_bad(path, b, 4096, 0, 0, 5, 16000, 16, 0, 0) == 0) {
        fprintf(stderr, "APM with shift=0 accepted\n"); bad = 1;
    }
    if (load_bad(path, b, 4096, 0, 0, 5, 0, 16, 80, 0) == 0) {
        fprintf(stderr, "APM with rate=0 accepted\n"); bad = 1;
    }
    if (load_bad(path, b, 4096, 0, 0, 5, 16000, 0, 80, 0) == 0) {
        fprintf(stderr, "APM with bits=0 accepted\n"); bad = 1;
    }

    /* Malformed LsfSharpen intervals/iterations must be clamped, not index past the 4-entry gap table. */
    snprintf(ini, sizeof ini, "/tmp/onecore_audit_%ld.INI", (long)getpid());
    {
        FILE *f = fopen(ini, "w");
        ZbVoice v;
        if (!f) return 2;
        fputs("[LsfSharpen]\nIntervals=100\nIterations=1000000\n", f);
        fclose(f);
        memset(&v, 0, sizeof v);
        if (zb_ini_load(&v, ini) != 0 || v.cfg.sh_intervals > 5 || v.cfg.sh_iters > 64) {
            fprintf(stderr, "INI LsfSharpen not clamped: intervals=%d iters=%d\n",
                    v.cfg.sh_intervals, v.cfg.sh_iters);
            bad = 1;
        }
        fclose(fopen(ini, "w"));  /* truncate */
        unlink(ini);
    }

    /* A ziraprobe row with an absurd phone count must not allocate/parse it. */
    {
        ZbVoice v;
        ZbGolden g;
        FILE *f;
        char zp[256];
        snprintf(zp, sizeof zp, "/tmp/onecore_audit_%ld.probe", (long)getpid());
        f = fopen(zp, "w");
        if (!f) return 2;
        fputs("FeatureExtract n=2\n f0 cnt=100001: 0:1\n", f);
        fclose(f);
        memset(&v, 0, sizeof v);
        v.nfeat = 1;
        v.featcol[0] = 0;
        if (zb_load_ziraprobe(zp, &v, &g) != 0 || g.nutt != 1 ||
            g.utt[0].nphone != 0 || g.utt[0].ph != NULL) {
            fprintf(stderr, "ziraprobe accepted an excessive phone count\n");
            bad = 1;
        }
        zb_golden_free(&g);
        unlink(zp);
    }

    /* A failed WAV write must report an error. */
    if (access("/dev/full", W_OK) == 0) {
        short pcm[4] = {1, 2, 3, 4};
        if (zb_write_wav("/dev/full", pcm, 4) == 0) {
            fprintf(stderr, "WAV write to /dev/full reported success\n"); bad = 1;
        }
    }
    free(b);
    if (bad) { fprintf(stderr, "onecore_audit_test: FAILED\n"); return 1; }
    printf("onecore_audit_test: ok\n");
    return 0;
}
