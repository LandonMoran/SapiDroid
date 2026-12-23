/* Hardening test for zf1_poly.c / zf1_fst.c loader and error paths: corrupt offsets and OOM.
 * Build with ASan/UBSan and --wrap=malloc,--wrap=realloc:
 *   cc -std=c99 -O1 -g -fsanitize=address,undefined -Iengine \
 *      -ffunction-sections -fdata-sections -Wl,--gc-sections \
 *      -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc engine/tests/zf1_loader_hardening_host_test.c \
 *      engine/zf1_poly.c engine/zf1_lex.c engine/zf1_util.c engine/zf1_fst.c engine/zf1_dat.c -lm \
 *      -o /tmp/zf1_loader_hardening_host_test
 */
#include "zf1_pos.h"
#include "zf1_fst.h"
#include "zf1_int.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fail_malloc, fail_realloc, fail_calloc;
static long fail_malloc_at, fail_calloc_at, fail_realloc_at;
static long count_malloc, count_calloc, count_realloc;
static size_t fail_malloc_min, fail_calloc_min, fail_realloc_min, fail_realloc_exact;
static long fail_realloc_exact_nth = 1, fail_realloc_exact_seen;
void *__real_malloc(size_t);
void *__real_calloc(size_t, size_t);
void *__real_realloc(void *, size_t);
static int inject_fail(int *flag, long *count, long at, size_t bytes, size_t min)
{
    if (*flag) return 1;
    (*count)++;
    if (at && *count == at && bytes >= min) return 1;
    return 0;
}
void *__wrap_malloc(size_t n)
{
    if (inject_fail(&fail_malloc, &count_malloc, fail_malloc_at, n, fail_malloc_min)) return NULL;
    return __real_malloc(n);
}
void *__wrap_calloc(size_t n, size_t z)
{
    size_t bytes = n && z > (size_t)-1 / n ? (size_t)-1 : n * z;
    if (inject_fail(&fail_calloc, &count_calloc, fail_calloc_at, bytes, fail_calloc_min)) return NULL;
    return __real_calloc(n, z);
}
void *__wrap_realloc(void *p, size_t n)
{
    if (fail_realloc_exact) {
        count_realloc++;
        if (n == fail_realloc_exact && ++fail_realloc_exact_seen == fail_realloc_exact_nth) return NULL;
        return __real_realloc(p, n);
    }
    if (inject_fail(&fail_realloc, &count_realloc, fail_realloc_at, n, fail_realloc_min)) return NULL;
    return __real_realloc(p, n);
}
static void clear_fail(void)
{
    fail_malloc = fail_realloc = fail_calloc = 0;
    fail_malloc_at = fail_calloc_at = fail_realloc_at = 0;
    fail_malloc_min = fail_calloc_min = fail_realloc_min = fail_realloc_exact = 0;
    fail_realloc_exact_nth = 1; fail_realloc_exact_seen = 0;
    count_malloc = count_calloc = count_realloc = 0;
}

static void put16(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

/* zf1_pron_set: a malloc failure must not write through a NULL buffer or change the word. */
static int test_pron_malloc(void)
{
    zf1_phoneset ps;
    zf_word w;
    uint16_t ids[2] = {11, 22};
    memset(&ps, 0, sizeof ps);
    zf_word_init(&w);
    w.i278 = 0;
    int cur0 = w.cur_pron;
    fail_malloc = 1;
    zf1_pron_set(&ps, &w, ids, 2, 13);
    fail_malloc = 0;
    if (w.nprons != 0 || w.prons != NULL || w.pron != NULL || w.cur_pron != cur0 || w.i278 != 0) {
        fprintf(stderr, "pron malloc failure changed the word\n");
        return 1;
    }
    zf_word_free(&w);
    return 0;
}

/* zf1_pron_set: a realloc failure must free its temporary and leave the word unchanged. */
static int test_pron_realloc(void)
{
    zf1_phoneset ps;
    zf_word w;
    uint16_t ids[2] = {11, 22};
    memset(&ps, 0, sizeof ps);
    zf_word_init(&w);
    w.i278 = 0;
    int cur0 = w.cur_pron;
    fail_realloc = 1;
    zf1_pron_set(&ps, &w, ids, 2, 13);
    fail_realloc = 0;
    if (w.nprons != 0 || w.prons != NULL || w.pron != NULL || w.cur_pron != cur0 || w.i278 != 0) {
        fprintf(stderr, "pron realloc failure changed the word\n");
        return 1;
    }
    zf_word_free(&w);
    return 0;
}

static void make_poly_dat(zf1_dat *d, uint8_t *buf, size_t n)
{
    memset(d, 0, sizeof *d);
    d->nres = 1;
    d->res[0].type1 = 0xe849e61bu;
    d->res[0].id1 = 0x4a3c699eu;
    d->res[0].p = buf;
    d->res[0].n = n;
}

static int run_poly_bad(const uint8_t *buf, size_t n)
{
    zf1_dat d;
    zf1_pos p;
    zf_wordlist wl;
    zf_word w;
    int rc;
    make_poly_dat(&d, (uint8_t *)buf, n);
    memset(&p, 0, sizeof p);
    p.dat = &d;
    memset(&wl, 0, sizeof wl);
    memset(&w, 0, sizeof w);
    zf_word_init(&w);
    w.type = 0;
    w.text = zf_strdup_a("abc");
    w.i278 = 0;
    wl.w = &w; wl.n = 1; wl.cap = 1;
    rc = zf1_poly_rules(&p, &wl);
    zf1_poly_free(&p);
    zf_word_free(&w);
    return rc;
}

/* ruletab_init accepted wo=0x3c with only 4 bytes left: find_word read past the heap buffer. */
static int test_poly_word_table_oob(void)
{
    uint8_t *buf = (uint8_t *)malloc(0x40);
    int rc;
    memset(buf, 0, 0x40);
    put32(buf + 4, 1); put32(buf + 8, 1); put32(buf + 0xc, 0x20); put32(buf + 0x10, 0x3c);
    rc = run_poly_bad(buf, 0x40);
    free(buf);
    if (rc != -1) {
        fprintf(stderr, "truncated poly word table accepted (rc=%d)\n", rc);
        return 1;
    }
    return 0;
}

/* A word record whose string offset points past the resource must not be read. */
static int test_poly_word_string_oob(void)
{
    uint8_t *buf = (uint8_t *)malloc(0x60);
    int rc;
    memset(buf, 0, 0x60);
    put32(buf + 4, 1); put32(buf + 8, 1); put32(buf + 0xc, 0x20); put32(buf + 0x10, 0x30);
    put32(buf + 0x30 + 4, 0x60);   /* word string offset == end */
    put32(buf + 0x30 + 8, 0);
    put32(buf + 0x30 + 12, 0);
    rc = run_poly_bad(buf, 0x60);
    free(buf);
    if (rc != 0) {
        fprintf(stderr, "bad word string offset failed unexpectedly (rc=%d)\n", rc);
        return 1;
    }
    return 0;
}

/* A word record whose rules offset points past the resource must not be read. */
static int test_poly_rules_oob(void)
{
    uint8_t *buf = (uint8_t *)malloc(0x80);
    int rc;
    memset(buf, 0, 0x80);
    put32(buf + 4, 1); put32(buf + 8, 1); put32(buf + 0xc, 0x20); put32(buf + 0x10, 0x30);
    put32(buf + 0x30 + 4, 0x60);   /* word string at 0x60 */
    put16(buf + 0x60, 3); put16(buf + 0x62, 'a'); put16(buf + 0x64, 'b'); put16(buf + 0x66, 'c');
    put32(buf + 0x30 + 8, 1);      /* one rule */
    put32(buf + 0x30 + 12, 0x7e);  /* only 2 bytes left, rule record needs 16 */
    rc = run_poly_bad(buf, 0x80);
    free(buf);
    if (rc != 0) {
        fprintf(stderr, "bad rules offset failed unexpectedly (rc=%d)\n", rc);
        return 1;
    }
    return 0;
}

/* A rule condition's value-string offset points past the resource: op_eval read past the blob. */
static int test_poly_condition_oob(void)
{
    uint8_t *buf = (uint8_t *)malloc(0x90);
    int rc;
    memset(buf, 0, 0x90);
    put32(buf + 4, 1); put32(buf + 8, 1); put32(buf + 0xc, 0x20); put32(buf + 0x10, 0x30);
    put32(buf + 0x20, 1);           /* param 0 has string type */
    put32(buf + 0x30 + 4, 0x60);
    put16(buf + 0x60, 3); put16(buf + 0x62, 'a'); put16(buf + 0x64, 'b'); put16(buf + 0x66, 'c');
    put32(buf + 0x30 + 8, 1);
    put32(buf + 0x30 + 12, 0x70);   /* rule at 0x70 */
    put32(buf + 0x70 + 8, 1);       /* one condition */
    put32(buf + 0x70 + 12, 0x80);   /* condition at 0x80 */
    put32(buf + 0x80, 0);           /* param 0 (word text, string) */
    put32(buf + 0x80 + 4, 6);       /* op 6: exact string compare */
    put32(buf + 0x80 + 12, 0x90);   /* value offset == end */
    rc = run_poly_bad(buf, 0x90);
    free(buf);
    if (rc != 0) {
        fprintf(stderr, "bad condition value offset failed unexpectedly (rc=%d)\n", rc);
        return 1;
    }
    return 0;
}

/* Minimal valid TN network blob with rule 0's bstate set past nB. */
static int test_net_bstate_oob(void)
{
    uint8_t *blob = (uint8_t *)calloc(1, 136);
    zf1_net *net;
    int ok;
    static const uint8_t magic[16] = {0x78,0x90,0x33,0x8c,0x86,0xfb,0xeb,0x40,0x84,0xde,0x7f,0xb7,0xad,0xd3,0x74,0x06};
    memcpy(blob, magic, 16);
    put16(blob + 24, 1);       /* nsym = 1 */
    /* all seven array counts are zero; rule 0 starts at byte 60 */
    put32(blob + 60 + 4, 1);   /* bstate = 1, but nB = 0 */
    net = zf1_net_load(blob, 136);
    if (!net) { free(blob); fprintf(stderr, "minimal net blob rejected\n"); return 1; }
    ok = zf1_net_category_supported(net, NULL, 0);
    zf1_net_free(net);
    free(blob);
    if (ok != 0) {
        fprintf(stderr, "corrupt bstate reported a supported category\n");
        return 1;
    }
    return 0;
}


/* Build a minimal valid network. kind=0: one rule accepts "a" through one terminal arc.
 * kind=1: rule 0 has 600 nonterminal arcs that predict empty rules 1..600, which grows the
 * parser edge/hash/map/agenda tables past their initial capacity.
 * kind=2: rule 0 has 1200 nonterminal arcs, so the 1024th new processed-edge key grows htused
 * inside add_edge (not in ht_set). */
static size_t build_parse_net(int kind, uint8_t **out)
{
    int grow = kind != 0;
    int N = kind == 2 ? 1200 : 600;
    int nsym = grow ? N + 1 : 1;
    int nB = grow ? 2 : 1;
    int nC = grow ? N : 1;
    int nD = grow ? 0 : 2;
    int nE = grow ? 0 : 2;
    size_t s1 = grow ? 0 : 8;
    size_t b3 = kind == 2 ? 8192 : grow ? 4096 : 64;
    size_t size = 60 + 64 * (size_t)nsym + 12 * (size_t)nB + 16 * (size_t)nC + 4 * (size_t)nD +
                  28 * (size_t)nE + 3 * 8 + s1 + b3;
    uint8_t *blob = (uint8_t *)calloc(1, size);
    static const uint8_t magic[16] = {0x78,0x90,0x33,0x8c,0x86,0xfb,0xeb,0x40,0x84,0xde,0x7f,0xb7,0xad,0xd3,0x74,0x06};
    size_t p = 60, A, B, C, D, E, s1p, b3p;
    int i;
    *out = blob;
    memcpy(blob, magic, 16);
    put16(blob + 24, (uint32_t)nsym);
    put32(blob + 28, (uint32_t)nB);
    put32(blob + 32, (uint32_t)nC);
    put32(blob + 36, (uint32_t)nD);
    put32(blob + 40, (uint32_t)nE);
    put16(blob + 56, 1);                    /* d0 = 1 (edge id 0 is the null child) */
    A = p; p += 64 * (size_t)nsym;
    B = p; p += 12 * (size_t)nB;
    C = p; p += 16 * (size_t)nC;
    D = p; p += 4 * (size_t)nD;
    E = p; p += 28 * (size_t)nE;
    /* F, G, H counts are zero */
    put32(blob + p, 1); p += 4; put32(blob + p, (uint32_t)s1); p += 4; s1p = p; p += s1;
    put32(blob + p, 1); p += 4; put32(blob + p, 0); p += 4;              /* empty s2 */
    put32(blob + p, 1); p += 4; put32(blob + p, (uint32_t)b3); p += 4; b3p = p;
    if (grow) {
        size_t empty_off = 4 * ((size_t)N + 1);
        put32(blob + A + 4, 0); put32(blob + A + 56, 1);                 /* rule 0: bstate 0, nullable */
        for (i = 1; i < nsym; i++) { put32(blob + A + 64 * (size_t)i + 4, 1); put32(blob + A + 64 * (size_t)i + 56, 1); }
        put32(blob + B + 4, 0); put16(blob + B + 8, (uint32_t)N);
        put32(blob + B + 12 + 4, (uint32_t)empty_off); put16(blob + B + 12 + 8, 0);
        put16(blob + b3p + 0, (uint32_t)N);
        for (i = 0; i < N; i++) {
            put16(blob + b3p + 4 + 4 * (size_t)i, (uint32_t)i);
            put16(blob + C + 16 * (size_t)i + 2, 0);
            put16(blob + C + 16 * (size_t)i + 8, (uint32_t)(i + 1));
            put16(blob + C + 16 * (size_t)i + 12, 0);
        }
        put16(blob + b3p + empty_off, 0);
    } else {
        put32(blob + A + 4, 0); put32(blob + A + 56, 1);                 /* rule 0: bstate 0, nullable */
        put32(blob + B + 4, 0); put16(blob + B + 8, 0);                  /* no nonterminal arcs */
        put16(blob + b3p + 0, 1); put16(blob + b3p + 4, 0);              /* one terminal arc: id 0 */
        put16(blob + C + 0, 0); put16(blob + C + 2, 0xFFFFu);            /* arc: next = complete */
        put32(blob + C + 8, 0); put32(blob + C + 12, 1);                 /* input D[0], output D[1] */
        put32(blob + D + 0, 16); put32(blob + D + 4, 32);                /* DLIST offsets in b3 */
        put16(blob + b3p + 16, 1); put32(blob + b3p + 20, 0);            /* input label 0 */
        put16(blob + b3p + 32, 1); put32(blob + b3p + 36, 1);            /* output label 1 */
        put32(blob + E + 4, 1); put32(blob + E + 8, 1); put16(blob + E + 12, 1); put32(blob + E + 16, 0);
        put16(blob + E + 20, 0xFFFFu);
        put32(blob + E + 28 + 0, 0); put32(blob + E + 28 + 4, 1);
        put32(blob + E + 28 + 8, 1); put16(blob + E + 28 + 12, 1);
        put16(blob + E + 28 + 20, 0); put32(blob + E + 28 + 24, 0xFFFFFFFFu);
        put16(blob + s1p + 0, 0); put16(blob + s1p + 2, 'a'); put16(blob + s1p + 4, 0);
    }
    return size;
}

/*--- CRF/poly OOM and corrupt-index cases ---*/
/* Build one-model CRF list resource (d49f77b9/3e135d7f) sized 512 bytes.  nlabels=0 gives the
 * corrupt-model case; corrupt_trie makes the trie root select E index 255 (past nE=1). */
static void build_crf_blob(int nlabels, int corrupt_trie, uint8_t **out, size_t *outn)
{
    size_t sz = 512, o = 32, mb = 32, pool = 256, toff;
    uint8_t *b = (uint8_t *)calloc(1, sz);
    static const char tpl[] = "U00:IsInList(\"A\")/IsInList(\"B\")/IsInList(\"C\")/IsInList(\"D\")";
    int n = 0;
    *out = b; *outn = sz;
    put32(b + 0, 20);           /* name pool at 20 */
    put32(b + 4, mb);           /* models base 32 */
    put32(b + 8, 1);            /* one model */
    put32(b + 12, 0);           /* model offset 0 */
    put32(b + 16, 0);           /* name offset 0 */
    put16(b + 20, 'A'); put16(b + 22, 'B'); put16(b + 24, 'C'); put16(b + 26, 0);
    put32(b + o + 0x24, (uint32_t)(pool - o));   /* pool offset relative to model */
    put32(b + o + 0x2c, (uint32_t)nlabels);
    put32(b + o + 0x30, nlabels ? 1u : 0u);      /* one template when labels exist */
    put32(b + o + 0x34, nlabels ? 0x38u : 0x30u);/* trie size */
    put32(b + o + 0x40, 0x3f800000u);            /* scale 1.0f */
    if (nlabels) {
        put32(b + o + 0x44, 0);                  /* label 0 at pool+0: empty string */
        put32(b + o + 0x48, 8);                  /* template 0 at pool+8 */
        put16(b + pool + 0, 0);
    }
    while (tpl[n] && n < 90) { put16(b + pool + 8 + 2 * (size_t)n, (uint16_t)(unsigned char)tpl[n]); n++; }
    put16(b + pool + 8 + 2 * (size_t)n, 0);
    toff = o + 0x44 + 4 * (size_t)(nlabels + (nlabels ? 1 : 0));
    if (nlabels) {
        put16(b + toff + 0xc, 1);                /* nA = 1 */
        put16(b + toff + 0x1c, 1); put16(b + toff + 0x1e, 0);
        put32(b + toff + 0x1c, 1);               /* nE = 1 */
        put32(b + toff + 0x28, 0x36);            /* root at +0x36 */
        put16(b + toff + 0x30, 0xFFFF);          /* A[0]: threshold 65535 */
        put16(b + toff + 0x32, 0xFFFF);          /* E[0].ch = 0xFFFF (no match) */
        put16(b + toff + 0x34, 0x2);             /* E[0].flags: stop branch */
        b[toff + 0x36] = corrupt_trie ? 0xFF : 0x00;
    } else {
        put16(b + toff + 0xe, 0);
        put32(b + toff + 0x28, 0x30);            /* root at +0x30 */
        b[toff + 0x30] = 0;
    }
}

static int run_poly_crf_buf(const uint8_t *buf, size_t n)
{
    zf1_dat d;
    zf1_pos p;
    zf_word w;
    zf_wordlist wl;
    int rc;
    memset(&d, 0, sizeof d);
    d.nres = 1;
    d.res[0].type1 = 0xd49f77b9u;
    d.res[0].id1 = 0x3e135d7fu;
    d.res[0].p = buf;
    d.res[0].n = n;
    memset(&p, 0, sizeof p);
    p.dat = &d;
    memset(&w, 0, sizeof w);
    zf_word_init(&w);
    w.type = 0;
    w.text = zf_strdup_a("ABC");
    w.ci = zf_strdup_a("ABC");
    memset(&wl, 0, sizeof wl);
    wl.w = &w; wl.n = 1; wl.cap = 1;
    rc = zf1_poly_crf(&p, &wl);
    zf1_poly_free(&p);
    zf_word_free(&w);
    return rc;
}

/* nlabels == 0 must be rejected (crf_eval otherwise reads m->labels[0] == NULL). */
static int test_poly_crf_zero_labels(void)
{
    uint8_t *b;
    size_t n;
    int rc;
    build_crf_blob(0, 0, &b, &n);
    rc = run_poly_crf_buf(b, n);
    free(b);
    if (rc != 0) { fprintf(stderr, "zero-label CRF rejected rc=%d\n", rc); return 1; }
    return 0;
}

/* A corrupt trie node selecting E index 255 must not read past the CRF resource. */
static int test_poly_crf_trie_oob(void)
{
    uint8_t *b;
    size_t n;
    int rc;
    build_crf_blob(1, 1, &b, &n);
    rc = run_poly_crf_buf(b, n);
    free(b);
    if (rc != 0) { fprintf(stderr, "corrupt CRF trie rc=%d\n", rc); return 1; }
    return 0;
}

/* Every calloc failure while loading/using a CRF model with template arguments must clean up. */
static int test_poly_crf_oom(void)
{
    uint8_t *b;
    size_t n;
    long k;
    build_crf_blob(1, 0, &b, &n);
    for (k = 1; k <= 8; k++) {
        int rc;
        clear_fail();
        fail_calloc_at = k;
        fail_calloc_min = 1;
        rc = run_poly_crf_buf(b, n);
        clear_fail();
        if (rc != 0 && rc != -1) { fprintf(stderr, "bad CRF OOM rc %d calloc %ld\n", rc, k); free(b); return 1; }
    }
    free(b);
    return 0;
}

/* Sweep every malloc/calloc/realloc call on both parse paths. Each injected failure must
 * return cleanly (no crash or leak), and a normal parse on the reused parser buffers must
 * still succeed afterward. */
static int test_net_parse_oom_sweep(void)
{
    int kind, which;
    static const char *names[3] = {"malloc", "calloc", "realloc"};
    for (kind = 0; kind < 2; kind++) {
        uint8_t *blob;
        size_t size = build_parse_net(kind, &blob);
        for (which = 0; which < 3; which++) {
            long total = 0, k;
            zf1_net *probe = zf1_net_load(blob, size);
            zf1_netres res;
            if (!probe) { free(blob); fprintf(stderr, "parse net rejected\n"); return 1; }
            clear_fail();
            if (zf1_net_parse(probe, (const zf_char *)"a", 1, 0, 0, NULL, 0, &res) != 0) {
                fprintf(stderr, "normal parse failed (kind %d)\n", kind); zf1_net_free(probe); free(blob); return 1;
            }
            zf1_netres_free(&res);
            total = which == 0 ? count_malloc : which == 1 ? count_calloc : count_realloc;
            zf1_net_free(probe);
            if (total > 300) total = 300;
            for (k = 1; k <= total; k++) {
                zf1_net *net;
                int rc;
                clear_fail();
                net = zf1_net_load(blob, size);
                if (!net) { fprintf(stderr, "net load failed during sweep\n"); free(blob); return 1; }
                clear_fail();
                if (which == 0) { fail_malloc_at = k; fail_malloc_min = 1; }
                else if (which == 1) { fail_calloc_at = k; fail_calloc_min = 1; }
                else { fail_realloc_at = k; fail_realloc_min = 1; }
                rc = zf1_net_parse(net, (const zf_char *)"a", 1, 0, 0, NULL, 0, &res);
                clear_fail();
                if (rc != 0 && rc != -1) { fprintf(stderr, "bad rc %d (%s fail %ld kind %d)\n", rc, names[which], k, kind); zf1_net_free(net); free(blob); return 1; }
                if (kind == 1 && rc == 0 && res.found) { fprintf(stderr, "grow net matched?\n"); zf1_netres_free(&res); zf1_net_free(net); free(blob); return 1; }
                zf1_netres_free(&res);
                /* normal parse on the same net must still work after the failed one */
                rc = zf1_net_parse(net, (const zf_char *)"a", 1, 0, 0, NULL, 0, &res);
                if (rc != 0) { fprintf(stderr, "parse after OOM failed (%s fail %ld kind %d)\n", names[which], k, kind); zf1_net_free(net); free(blob); return 1; }
                if (kind == 0 && (res.found != 1 || res.nleaves != 1 || res.leaves[0].len != 1 || res.leaves[0].text[0] != 'a')) {
                    fprintf(stderr, "wrong parse after OOM (%s fail %ld)\n", names[which], k); zf1_netres_free(&res); zf1_net_free(net); free(blob); return 1;
                }
                zf1_netres_free(&res);
                zf1_net_free(net);
            }
        }
        free(blob);
    }
    return 0;
}

/* Direct guard test for add_edge's htused growth: kind=2 makes the 1024th new processed-edge key
 * realloc htused (8192 bytes) from add_edge. The failure must abort cleanly; without the guard
 * add_edge writes the hash slot through the NULL realloc result. */
static int test_net_parse_add_edge_oom(void)
{
    uint8_t *blob;
    size_t size = build_parse_net(2, &blob);
    zf1_net *net = zf1_net_load(blob, size);
    zf1_netres res;
    int rc;
    if (!net) { free(blob); fprintf(stderr, "add_edge net rejected\n"); return 1; }
    memset(&res, 0, sizeof res);
    rc = zf1_net_parse(net, (const zf_char *)"a", 1, 0, 0, NULL, 0, &res);
    if (rc != 0 || res.err != 0 || res.found) {
        fprintf(stderr, "add_edge net normal parse failed rc=%d err=%d found=%d\n", rc, res.err, res.found);
        zf1_netres_free(&res); zf1_net_free(net); free(blob); return 1;
    }
    zf1_netres_free(&res);
    zf1_net_free(net);
    net = zf1_net_load(blob, size);
    if (!net) { free(blob); fprintf(stderr, "add_edge net reload failed\n"); return 1; }
    clear_fail();
    fail_realloc_exact = 8192;
    fail_realloc_exact_nth = 2;   /* first 8192 is map_list[512]; second is add_edge htused[2048] */
    memset(&res, 0, sizeof res);
    rc = zf1_net_parse(net, (const zf_char *)"a", 1, 0, 0, NULL, 0, &res);
    clear_fail();
    if (rc != 0 || res.err != -1 || res.found || res.nedges < 1024) {
        fprintf(stderr, "add_edge OOM not clean: rc=%d err=%d found=%d nedges=%d\n",
                rc, res.err, res.found, res.nedges);
        zf1_netres_free(&res); zf1_net_free(net); free(blob); return 1;
    }
    zf1_netres_free(&res);
    rc = zf1_net_parse(net, (const zf_char *)"a", 1, 0, 0, NULL, 0, &res);
    if (rc != 0 || res.err != 0 || res.found) {
        fprintf(stderr, "add_edge parse after OOM failed rc=%d err=%d\n", rc, res.err);
        zf1_netres_free(&res); zf1_net_free(net); free(blob); return 1;
    }
    zf1_netres_free(&res);
    zf1_net_free(net);
    free(blob);
    return 0;
}

/* A corrupt rule state table index must not make the terminal loop read past B. */
static int test_net_parse_bstate_oob(void)
{
    uint8_t *blob;
    size_t size = build_parse_net(0, &blob);
    zf1_net *net;
    zf1_netres res;
    int rc;
    /* rule 0 starts at A=60; bstate is at +4 */
    put32(blob + 64, 0x1000);   /* nB is 1 */
    net = zf1_net_load(blob, size);
    if (!net) { free(blob); fprintf(stderr, "net rejected\n"); return 1; }
    memset(&res, 0, sizeof res);
    rc = zf1_net_parse(net, (const zf_char *)"a", 1, 0, 0, NULL, 0, &res);
    zf1_netres_free(&res);
    zf1_net_free(net);
    free(blob);
    if (rc != 0) { fprintf(stderr, "bstate OOB rc=%d\n", rc); return 1; }
    return 0;
}

/* A terminal arc id past nC must be rejected instead of reading past C. */
static int test_net_parse_arc_oob(void)
{
    uint8_t *blob;
    size_t size = build_parse_net(0, &blob);
    zf1_net *net;
    zf1_netres res;
    int rc;
    /* terminal list arc id is at b3 offset 4; find b3: after header 60 + A(64) + B(12) + C(16) + D(8) + E(56) + 3*8 + s1(8) */
    size_t b3 = 60 + 64 + 12 + 16 + 8 + 56 + 24 + 8;
    put16(blob + b3 + 4, 5);   /* nC is 1 */
    net = zf1_net_load(blob, size);
    if (!net) { free(blob); fprintf(stderr, "net rejected\n"); return 1; }
    memset(&res, 0, sizeof res);
    rc = zf1_net_parse(net, (const zf_char *)"a", 1, 0, 0, NULL, 0, &res);
    zf1_netres_free(&res);
    zf1_net_free(net);
    free(blob);
    if (rc != 0) { fprintf(stderr, "arc OOB rc=%d\n", rc); return 1; }
    return 0;
}

int main(int argc, char **argv)
{
    const char *which = argc > 1 ? argv[1] : NULL;
    int bad = 0;
#define RUN(name, fn) do { if (!which || !strcmp(which, name)) { int r_ = (fn)(); fprintf(stderr, "%s: %s\n", name, r_ ? "FAIL" : "ok"); bad |= r_; } } while (0)
    RUN("pron_malloc", test_pron_malloc);
    RUN("pron_realloc", test_pron_realloc);
    RUN("poly_word_table_oob", test_poly_word_table_oob);
    RUN("poly_word_string_oob", test_poly_word_string_oob);
    RUN("poly_rules_oob", test_poly_rules_oob);
    RUN("poly_condition_oob", test_poly_condition_oob);
    RUN("net_bstate_oob", test_net_bstate_oob);
    RUN("poly_crf_zero_labels", test_poly_crf_zero_labels);
    RUN("poly_crf_trie_oob", test_poly_crf_trie_oob);
    RUN("poly_crf_oom", test_poly_crf_oom);
    RUN("net_parse_bstate_oob", test_net_parse_bstate_oob);
    RUN("net_parse_arc_oob", test_net_parse_arc_oob);
    RUN("net_parse_oom_sweep", test_net_parse_oom_sweep);
    RUN("net_parse_add_edge_oom", test_net_parse_add_edge_oom);
#undef RUN
    if (bad) { fprintf(stderr, "zf1_loader_hardening_host_test: FAILED\n"); return 1; }
    if (!which) fprintf(stderr, "zf1_loader_hardening_host_test: ok\n");
    return 0;
}
