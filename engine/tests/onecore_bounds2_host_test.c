/* onecore_bounds2_host_test - corrupt lex/POS/post/tree inputs must fail safely, never read/write out of bounds.
 * Link with the OneCore engine sources and run under ASan/UBSan for the strongest check. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "zf1_int.h"
#include "zf1_lex.h"
#include "zf1_ana.h"
#include "zf1_pos.h"
#include "zf1_post.h"
#include "zf2.h"
#include "zf2_int.h"

static void wr16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void wr32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }

static int test_lex_decode(void)
{
    uint8_t hash = 0, wordbuf[64];
    uint16_t s0[2] = {'a', 0};
    uint16_t n0[6] = {0xffff, 0, 0xffff, 0, 0, 1};   /* leaves 0,1; root 2 */
    uint16_t s5[2] = {5, 0};
    zf1_lex lx;
    zf1_lexent e;
    zf_char w[2] = {'a', 0};
    int rc;

    /* Entry decode must stop when p reaches the end of the bitstream.
     * codec0: bit 0 -> 'a', bit 1 -> terminator; every later nibble is type 1 with bit 3 clear. */
    memset(&lx, 0, sizeof lx);
    memset(wordbuf, 0x44, sizeof wordbuf);
    wordbuf[0] = 0x46;               /* bit 1 = terminator, bit 2 = type 1 header */
    lx.L = wordbuf; lx.size = sizeof wordbuf;
    lx.nslots = 1; lx.bits = 1; lx.hash = &hash;
    lx.words = wordbuf;
    lx.c[0].nsym = 2; lx.c[0].nnodes = 3; lx.c[0].root = 2; lx.c[0].nbits = 8;
    lx.c[0].sym = (const uint8_t *)s0; lx.c[0].node = (const uint8_t *)n0;
    lx.c[1].nsym = 2; lx.c[1].nnodes = 3; lx.c[1].root = 2; lx.c[1].nbits = 8;
    lx.c[1].sym = (const uint8_t *)s0; lx.c[1].node = (const uint8_t *)n0;
    lx.c[0].words = lx.c[1].words = wordbuf;
    rc = zf1_lex_lookup(&lx, w, 1, &e);
    if (rc != 1 || e.n != 1 || e.p[0].nph != 0) return 1;

    /* A 386-phone pronunciation must be stored with a terminator at ph[386]. */
    memset(wordbuf, 0, sizeof wordbuf);
    wordbuf[0] = 0x06;               /* 'a' bits (00), terminator bit 1, header bit 2 */
    wordbuf[49] = 0x01;              /* bit 392: phone-string terminator */
    lx.c[0].nsym = 2; lx.c[0].nnodes = 3; lx.c[0].root = 2; lx.c[0].nbits = 512;
    lx.c[1].nsym = 2; lx.c[1].nnodes = 3; lx.c[1].root = 2; lx.c[1].nbits = 512;
    lx.c[1].sym = (const uint8_t *)s5; lx.c[1].node = (const uint8_t *)n0;
    lx.c[0].words = lx.c[1].words = wordbuf;
    rc = zf1_lex_lookup(&lx, w, 1, &e);
    if (!rc || e.n != 1 || e.p[0].nph != ZF1_LEX_MAXPH || e.p[0].ph[ZF1_LEX_MAXPH] != 0) return 1;
    if (e.p[0].ph[0] != 5) return 1;

    return 0;
}

static int test_lex_attrset(void)
{
    uint8_t base[32], setstart[4];
    zf1_lex lx;
    memset(base, 0, sizeof base);
    memset(&lx, 0, sizeof lx);
    lx.L = base;
    lx.size = sizeof base;
    lx.ids = base;
    lx.setstart = setstart;
    lx.nsets = 1;
    wr32(setstart, 0x1000);      /* offset far past the buffer */
    if (zf1_lex_attrset(&lx, 1) != NULL) return 1;
    wr32(setstart, 0);
    memset(base, 1, sizeof base);
    wr16(base, 1); wr16(base + 2, 2);   /* no terminating 0 before the end */
    if (zf1_lex_attrset(&lx, 1) != NULL) return 1;
    wr16(base + 4, 0);
    if (zf1_lex_attrset(&lx, 1) != base) return 1;
    return 0;
}

static int test_ctab(void)
{
    uint8_t payload[64];
    zf1_dat d;
    zf1_ctab ct;
    const uint8_t *name = NULL, *pron = NULL;
    uint32_t flags = 0;

    memset(&d, 0, sizeof d);
    memset(payload, 0, sizeof payload);
    wr32(payload, 1);                 /* one record */
    wr32(payload + 4, 'A');
    wr32(payload + 8, 7);
    wr32(payload + 12, 0);            /* name offset: pool+0 */
    wr32(payload + 16, 4);            /* pron offset: pool+4 */
    wr16(payload + 20, 'a'); wr16(payload + 22, 0);
    wr16(payload + 24, 3); wr16(payload + 26, 0);
    d.nres = 1;
    d.res[0].type1 = 0xf6e4f50au; d.res[0].id1 = 0x80b9a5a3u;
    d.res[0].p = payload; d.res[0].n = 28;
    if (zf1_ctab_init(&ct, &d) != 0) return 1;
    if (!zf1_ctab_find(&ct, 'A', &name, &pron, &flags) || flags != 7) return 1;
    if (zf_rd16(name) != 'a' || zf_rd16(pron) != 3) return 1;
    if (zf1_ctab_find(&ct, 'B', NULL, NULL, NULL)) return 1;

    /* out-of-range pool offset must be rejected at load */
    d.res[0].n = 20;
    if (zf1_ctab_init(&ct, &d) == 0) return 1;
    d.res[0].n = 26;                  /* pool string without a u16 terminator */
    if (zf1_ctab_init(&ct, &d) == 0) return 1;
    memset(&ct, 0, sizeof ct);
    if (zf1_ctab_find(&ct, 'A', NULL, NULL, NULL)) return 1;
    return 0;
}

static int test_pos_regular(void)
{
    uint8_t payload[64];
    zf1_dat d;
    zf1_pos p;
    zf_wordlist wl;
    zf_word word;
    int rc;

    memset(&d, 0, sizeof d);
    memset(&p, 0, sizeof p);
    memset(&wl, 0, sizeof wl);
    memset(&word, 0, sizeof word);
    zf_word_init(&word);
    word.text = zf_strdup_a("abc");
    wl.w = &word;
    wl.n = 1;
    p.dat = &d;

    memset(payload, 0, sizeof payload);
    wr32(payload, 0x409);
    wr32(payload + 4, 20);
    wr32(payload + 8, 0x1000);       /* impossible record count */
    d.nres = 1;
    d.res[0].type1 = 0x5554ba64u; d.res[0].id1 = 0x09397c04u;
    d.res[0].p = payload; d.res[0].n = 12;
    if (zf1_pos_regular(&p, &wl, 0, 1) != 0) { zf_word_free(&word); return 1; }
    if (word.regular != NULL) { zf_word_free(&word); return 1; }

    /* valid empty tables: RegularText simply lower-cases the word */
    memset(payload, 0, sizeof payload);
    wr32(payload, 0x409);
    wr32(payload + 4, 20);
    for (int t = 0; t < 4; t++) wr32(payload + 8 + 4 * t, 0);
    d.res[0].n = 24;
    rc = zf1_pos_regular(&p, &wl, 0, 1);
    if (rc != 0 || !word.regular || word.regular[0] != 'a') { zf_word_free(&word); return 1; }
    zf_word_free(&word);
    return 0;
}

static int test_post(void)
{
    uint8_t pm[0x80], suf[12], quote[12], par[12];
    zf1_dat d;
    zf1_post p;
    zf_wordlist wl;
    zf_word word;
    int rc;

    memset(&d, 0, sizeof d);
    memset(pm, 0, sizeof pm);
    wr32(pm + 4, 0);                 /* nf = 0: must not index f[-1] */
    wr32(pm + 8, 1);                 /* one key */
    wr32(pm + 0xc, 0x40);            /* feature table */
    wr32(pm + 0x10, 0x20);           /* entry table */
    wr32(pm + 0x24, 0x50);           /* key offset */
    wr32(pm + 0x28, 0);
    wr32(pm + 0x2c, 0);
    wr16(pm + 0x50, 1); wr16(pm + 0x52, 'a');

    memset(suf, 0, sizeof suf);
    wr32(suf, 0x409); wr32(suf + 4, 20); wr32(suf + 8, 0x1000);
    memset(quote, 0, sizeof quote);
    wr32(quote, 0x409); wr32(quote + 4, 0x1000);
    memset(par, 0, sizeof par);
    wr32(par, 0x409); wr32(par + 4, 0x2c); wr32(par + 8, 0x1000);

    d.nres = 4;
    d.res[0].type1 = 0x00a2359eu; d.res[0].id1 = 0x4d4d5073u; d.res[0].p = pm; d.res[0].n = sizeof pm;
    d.res[1].type1 = 0x5554ba64u; d.res[1].id1 = 0x09397c04u; d.res[1].p = suf; d.res[1].n = sizeof suf;
    d.res[2].type1 = 0xb54490e3u; d.res[2].id1 = 0xe4c81da4u; d.res[2].p = quote; d.res[2].n = sizeof quote;
    d.res[3].type1 = 0xd8951565u; d.res[3].id1 = 0x52a33b0bu; d.res[3].p = par; d.res[3].n = sizeof par;
    if (zf1_post_init(&p, &d) != 0) return 1;
    if (p.nsuf[0] != 0 || p.nquote != 0 || p.par_ok) return 1;

    memset(&wl, 0, sizeof wl);
    memset(&word, 0, sizeof word);
    zf_word_init(&word);
    word.text = zf_strdup_a("a");
    wl.w = &word; wl.n = 1;
    rc = zf1_post_words(&p, &wl);
    if (rc != 0 || word.i180 != 8) { zf_word_free(&word); return 1; }
    zf_word_free(&word);
    return 0;
}

static int test_tree(void)
{
    Z2Sent s;
    Z2W w;
    memset(&s, 0, sizeof s);
    memset(&w, 0, sizeof w);
    if (z2_insert_word(&s, -1, &w) >= 0) { free(s.w); return 1; }
    if (z2_insert_word(&s, 1, &w) >= 0) { free(s.w); return 1; }
    if (z2_insert_word(&s, 0, &w) != 0 || s.nw != 1) { free(s.w); return 1; }
    free(s.w);
    return 0;
}

int main(void)
{
    int bad = 0;
    bad |= test_lex_decode();
    bad |= test_lex_attrset();
    bad |= test_ctab();
    bad |= test_pos_regular();
    bad |= test_post();
    bad |= test_tree();
    if (bad) { fprintf(stderr, "onecore_bounds2_host_test: FAILED\n"); return 1; }
    printf("onecore_bounds2_host_test: ok\n");
    return 0;
}
