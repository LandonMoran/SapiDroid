/* onecore_bounds3_host_test - malformed FST/CRF/NNM inputs and the CRF trie must fail safely. */
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include "zf1_fst.h"
#include "eva_crf.h"
#include "eva_voice.h"

static void put32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }

static void write_file(const char *path, const uint8_t *b, size_t n)
{
    FILE *f = fopen(path, "wb");
    if (!f) { perror(path); exit(1); }
    if (fwrite(b, 1, n, f) != n || fclose(f)) { perror(path); exit(1); }
}

int main(void)
{
    static const uint8_t magic[16] = {0x78,0x90,0x33,0x8c,0x86,0xfb,0xeb,0x40,0x84,0xde,0x7f,0xb7,0xad,0xd3,0x74,0x06};
    uint8_t b[256];
    char dir[] = "/tmp/onecore_bounds3_XXXXXX", path[256], err[256];
    if (!mkdtemp(dir)) return 1;

    /* Network header with a huge rule count and truncated sections. */
    memset(b, 0, sizeof b);
    memcpy(b, magic, 16);
    b[24] = 0xff; b[25] = 0xff; /* nsym */
    put32(b + 28, 0xffffffffu);
    if (zf1_net_load(b, 64) != NULL) return 1;
    if (zf1_net_load(b, sizeof b) != NULL) return 1;
    if (zf1_net_load(NULL, 0) != NULL) return 1;

    /* Corrupt NNM offsets/counts must be rejected without touching out-of-file data. */
    memset(b, 0, sizeof b);
    memcpy(b, "NNM ", 4);
    put32(b + 0x18 + 0x20, 0xfffffff0u);
    snprintf(path, sizeof path, "%s/bad", dir);
    { char f[300]; snprintf(f, sizeof f, "%s.NNM", path); write_file(f, b, 0x60); }
    if (eva_model_open(path, 0x409, NULL, err, sizeof err) != NULL) return 1;
    memset(b, 0, sizeof b);
    memcpy(b, "NNM ", 4);
    { char f[300]; snprintf(f, sizeof f, "%s.NNM", path); write_file(f, b, 0x60); }
    if (eva_model_open(path, 0x409, NULL, err, sizeof err) != NULL) return 1;

    /* Malformed NNM stream dimensions must be rejected by the NNM loader. */
    {
    uint8_t nnm[0x240];
    memset(nnm, 0, sizeof nnm);
    memcpy(nnm, "NNM ", 4);
    put32(nnm + 0x38, 0x80);            /* question block offset */
    put32(nnm + 0x40, 0x100);           /* model/stream block offset */
    put32(nnm + 0x48, 0x1e0);           /* string table offset */
    put32(nnm + 0x4c, 0x20);            /* string table size */
    put32(nnm + 0x44, 0);               /* model tail size */
    put32(nnm + 0x80, 0); put32(nnm + 0x84, 0); put32(nnm + 0x88, 3);  /* nframefeat, nframeq, nfeat */
    /* three feature string offsets (all 0), one question, four precision values */
    put32(nnm + 0x98, 1);               /* nq */
    put32(nnm + 0x9c, 0); put32(nnm + 0xa0, 0); put32(nnm + 0xa4, 0); put32(nnm + 0xa8, 0);
    put32(nnm + 0xac, 4);               /* nprec */
    nnm[0x1e0] = 0x53; nnm[0x1e1] = 0x34; nnm[0x1e2] = 0; nnm[0x1e3] = 0;  /* "A" under the NNM key */
    put32(nnm + 0x100, 1);              /* nstream */
    put32(nnm + 0x104, 1); put32(nnm + 0x108, 3);  /* type 1, nseg 3 */
    put32(nnm + 0x10c, 0); put32(nnm + 0x110, 1);
    put32(nnm + 0x114, 1); put32(nnm + 0x118, 2);  /* mismatched dim */
    put32(nnm + 0x11c, 3); put32(nnm + 0x120, 1);
    put32(nnm + 0x124, 0);              /* nw */
    snprintf(path, sizeof path, "%s/badnnm", dir);
    { char f[300]; snprintf(f, sizeof f, "%s.NNM", path); write_file(f, nnm, sizeof nnm); }
    memset(err, 0, sizeof err);
    if (eva_model_open(path, 0x409, NULL, err, sizeof err) != NULL || !strstr(err, "NNM")) {
        fprintf(stderr, "mismatched NNM stream dims not rejected: err=%s\n", err); return 1;
    }
    if (eva_model_open(NULL, 0x409, NULL, NULL, 0) != NULL) return 1;
    eva_model_set_debug(NULL, 1, 1);
    }

    /* Corrupt CRF header/offset must fail cleanly. */
    memset(b, 0, sizeof b);
    memcpy(b + 0x1c, "CRF", 3);
    put32(b + 0x24, 0xfffffff0u);
    snprintf(path, sizeof path, "%s/bad.BR2", dir);
    write_file(path, b, sizeof b);
    if (eva_crf_load(path, err, sizeof err) != NULL) return 1;
    write_file(path, b, 0x20);
    if (eva_crf_load(path, err, sizeof err) != NULL) return 1;

    /* Valid CRF (when the voice folder is supplied) must still enumerate every feature. */
    const char *vd = getenv("TTS_BENCH_ONECORE_DIR");
    if (vd) {
        snprintf(path, sizeof path, "%s/M1033Eva.BR2", vd);
        if (access(path, R_OK) == 0) {
            EvaCrf *m = eva_crf_load(path, err, sizeof err);
            long count = 0, bad;
            if (!m) { fprintf(stderr, "valid CRF rejected: %s\n", err); return 1; }
            bad = eva_crf_selfcheck(m, &count);
            if (bad || count != eva_crf_nfeatures(m)) { fprintf(stderr, "CRF selfcheck bad=%ld count=%ld nf=%d\n", bad, count, eva_crf_nfeatures(m)); return 1; }
            eva_crf_free(m);
        }
    }
    return 0;
}
