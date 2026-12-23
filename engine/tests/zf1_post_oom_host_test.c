/* zf1_post_oom_host_test - a failed sbuf_add allocation must fail the pattern match, not accept a
 * truncated feature string.  Link with -Wl,--wrap=realloc and zf1_post.c, zf1_util.c, zf1_dat.c. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include "zf1_int.h"
#include "zf1_post.h"

static int fail_realloc_at, realloc_calls;
void *__real_realloc(void *p, size_t n);
void *__wrap_realloc(void *p, size_t n)
{
    realloc_calls++;
    if (fail_realloc_at && realloc_calls == fail_realloc_at) return NULL;
    return __real_realloc(p, n);
}

static void wr16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void wr32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

/* One key "a" -> one rule whose condition evaluates feature 11 or 18 (the clause text buffers
 * built by sbuf_add).  The last feature id is always auto-filled with the mode string, so nf is
 * fid + 2.  Feature table entries are string-typed; op 1 compares the integer value (0) to 0. */
static void make_pm(uint8_t *pm, size_t size, int fid)
{
    int i, nf = fid + 2;
    memset(pm, 0, size);
    wr32(pm + 4, (uint32_t)nf);
    wr32(pm + 8, 1);                   /* one key */
    wr32(pm + 0x0c, 0x60);             /* feature type table */
    wr32(pm + 0x10, 0x20);             /* entry table */
    wr32(pm + 0x20 + 4, 0x30);         /* key string offset */
    wr32(pm + 0x20 + 8, 1);            /* one rule */
    wr32(pm + 0x20 + 12, 0x40);        /* rule offset */
    wr16(pm + 0x30, 1);                /* key length */
    wr16(pm + 0x32, 'a');
    wr32(pm + 0x40 + 4, 2);            /* rule result value */
    wr32(pm + 0x40 + 8, 1);            /* one condition */
    wr32(pm + 0x40 + 12, 0x50);        /* condition offset */
    wr32(pm + 0x50, (uint32_t)fid);    /* feature 11 / 18: sbuf_add clause text */
    wr32(pm + 0x50 + 4, 1);            /* op 1: m->ival == operand */
    wr32(pm + 0x50 + 12, 0);           /* operand 0 */
    if (size < (size_t)0x60 + 4 * (size_t)nf) { fprintf(stderr, "test blob too small\n"); exit(2); }
    for (i = 0; i < nf; i++) wr32(pm + 0x60 + 4 * i, 1);   /* all features are strings */
}

static int test_words(zf1_post *p)
{
    zf_word word;
    zf_wordlist wl;
    int rc;

    memset(&word, 0, sizeof word);
    memset(&wl, 0, sizeof wl);
    zf_word_init(&word);
    word.type = 0;
    word.text = zf_strdup_a("a");
    if (!word.text) return 1;
    wl.w = &word; wl.n = 1; wl.cap = 1;

    fail_realloc_at = 0;
    realloc_calls = 0;
    rc = zf1_post_words(p, &wl);
    if (rc != 0 || word.i180 != 2 || word.type != ZF_WT_PUNCT) {
        fprintf(stderr, "words normal: rc=%d i180=%d type=%d\n", rc, word.i180, word.type);
        zf_word_free(&word);
        return 1;
    }

    /* Fail the second append: the first sbuf_add leaves a partial " " buffer, and the old code
     * silently drops the second append yet still reports a matched rule. */
    zf_word_free(&word);
    zf_word_init(&word);
    word.type = 0;
    word.i180 = 77;
    word.text = zf_strdup_a("a");
    if (!word.text) return 1;
    fail_realloc_at = 2;
    realloc_calls = 0;
    rc = zf1_post_words(p, &wl);
    if (rc != -1 || word.i180 != 77 || word.type != 0) {
        fprintf(stderr, "words OOM: rc=%d i180=%d type=%d (expected -1 and untouched word)\n",
                rc, word.i180, word.type);
        zf_word_free(&word);
        return 1;
    }
    fail_realloc_at = 0;
    zf_word_free(&word);
    return 0;
}

static int test_sentence(zf1_post *p)
{
    zf_sentence s;
    zf1_postout o;
    zf_word word;
    int rc;

    memset(&s, 0, sizeof s);
    memset(&word, 0, sizeof word);
    zf_word_init(&word);
    word.type = 0;
    word.text = zf_strdup_a("a");
    if (!word.text) return 1;
    s.words = &word; s.nwords = 1;

    fail_realloc_at = 0;
    realloc_calls = 0;
    rc = zf1_post_sentence(p, &s, &o);
    if (rc != 0 || s.type != 2) {
        fprintf(stderr, "sentence normal: rc=%d type=%d\n", rc, s.type);
        zf1_postout_free(&o);
        free(s.quotes);
        for (int i = 0; i < s.npar; i++) free(s.par[i].el);
        free(s.par);
        zf_word_free(&word);
        return 1;
    }
    zf1_postout_free(&o);
    free(s.quotes);
    for (int i = 0; i < s.npar; i++) free(s.par[i].el);
    free(s.par);
    memset(&s, 0, sizeof s);
    s.words = &word; s.nwords = 1;
    s.type = 77;

    fail_realloc_at = 2;
    realloc_calls = 0;
    rc = zf1_post_sentence(p, &s, &o);
    if (rc != -1 || s.type != 77) {
        fprintf(stderr, "sentence OOM: rc=%d type=%d (expected -1 and untouched type)\n", rc, s.type);
        zf1_postout_free(&o);
        fail_realloc_at = 0;
        free(s.quotes);
        for (int i = 0; i < s.npar; i++) free(s.par[i].el);
        free(s.par);
        zf_word_free(&word);
        return 1;
    }
    fail_realloc_at = 0;
    zf1_postout_free(&o);
    free(s.quotes);
    for (int i = 0; i < s.npar; i++) free(s.par[i].el);
    free(s.par);
    zf_word_free(&word);
    return 0;
}

int main(void)
{
    static const int fids[2] = {11, 18};
    uint8_t pm[0x120];
    zf1_post p;
    int bad = 0;

    for (int f = 0; f < 2; f++) {
        memset(&p, 0, sizeof p);
        make_pm(pm, sizeof pm, fids[f]);
        p.pm = pm;
        p.pmsize = sizeof pm;
        bad |= test_words(&p);
        bad |= test_sentence(&p);
    }
    if (bad) {
        fprintf(stderr, "zf1_post_oom_host_test: FAILED\n");
        return 1;
    }
    printf("zf1_post_oom_host_test: ok\n");
    return 0;
}
