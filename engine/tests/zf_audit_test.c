/* zf_audit_test - regression tests for OneCore front-end audit fixes.
 * Build with ASan/UBSan and allocation wrappers:
 *   cc -std=c99 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined -Iengine \
 *      -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc engine/tests/zf_audit_test.c engine/all_sources.c \
 *      -lm -pthread -o /tmp/zf_audit_test
 * Run a single case with argv[1], or all cases with no argument.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <pthread.h>
#include "zf.h"
#include "zf1_int.h"
#include "zf1_lts.h"
#include "zf1_pron.h"
#include "zf1_tn.h"
#include "zf1_wb.h"
#include "zf1_frag.h"
#include "zf2_int.h"
#include "eva_crf.h"
#include "zf1_fst.h"

static int fail_malloc, fail_calloc, fail_realloc;
static long fail_malloc_at, fail_calloc_at, fail_realloc_at;
static long count_malloc, count_calloc, count_realloc;
void *__real_malloc(size_t);
void *__real_calloc(size_t, size_t);
void *__real_realloc(void *, size_t);
void *__wrap_malloc(size_t n)
{
    count_malloc++;
    if (fail_malloc || (fail_malloc_at && count_malloc == fail_malloc_at)) return NULL;
    return __real_malloc(n);
}
void *__wrap_calloc(size_t n, size_t z)
{
    count_calloc++;
    if (fail_calloc || (fail_calloc_at && count_calloc == fail_calloc_at)) return NULL;
    return __real_calloc(n, z);
}
void *__wrap_realloc(void *p, size_t n)
{
    count_realloc++;
    if (fail_realloc || (fail_realloc_at && count_realloc == fail_realloc_at)) return NULL;
    return __real_realloc(p, n);
}
static void clear_fail(void)
{
    fail_malloc = fail_calloc = fail_realloc = 0;
    fail_malloc_at = fail_calloc_at = fail_realloc_at = 0;
    count_malloc = count_calloc = count_realloc = 0;
}

static void wr16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void wr32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}

static void add_res(zf1_dat *d, uint32_t type1, uint32_t id1, const uint8_t *p, size_t n)
{
    zf1_res *r = &d->res[d->nres++];
    memset(r, 0, sizeof *r);
    r->type1 = type1; r->id1 = id1; r->p = p; r->n = n;
}

/* Truncated CART resource: zf1_cart_init must reject it without reading past size. */
static int test_cart_truncated(void)
{
    uint8_t b[44];
    zf1_cart c;
    int rc;
    memset(b, 0, sizeof b);
    wr32(b + 0, 12);     /* first symbol table: empty, ends at 12 */
    wr32(b + 12, 12);    /* second symbol table: empty, ends at 24 */
    wr32(b + 40, 8);     /* question-definition section declares 8 bytes but file ends at 44 */
    memset(&c, 0, sizeof c);
    rc = zf1_cart_init(&c, b, 44);
    if (rc == 0) { fprintf(stderr, "cart_truncated: accepted truncated resource\n"); return 1; }
    return 0;
}

/* Truncated word-breaker resource: zf1_wb_init must reject it without reading past size. */
static int test_wb_truncated(void)
{
    uint8_t small[4] = {0};
    zf1_dat d;
    zf1_wb wb;
    int rc;
    memset(&d, 0, sizeof d);
    add_res(&d, 0x629aa5c4u, 0x9756c4e5u, small, sizeof small);
    memset(&wb, 0, sizeof wb);
    rc = zf1_wb_init(&wb, &d, 0x409);
    if (rc == 0) { fprintf(stderr, "wb_truncated: accepted truncated resource\n"); return 1; }
    return 0;
}

/* A valid minimal CART with an oversized character table and an oversized onset table:
 * zf1_pron_init must validate both tables before they can be indexed. */
static int test_pron_tables(void)
{
    uint8_t cart[48], chart[4], onset[8];
    zf1_dat d;
    zf1_lex lx;
    zf1_phoneset ps;
    zf1_pron p;
    int rc;
    memset(cart, 0, sizeof cart);
    wr32(cart + 0, 12);
    wr32(cart + 12, 12);
    wr32(cart + 40, 8);
    memset(chart, 0, sizeof chart);
    wr32(chart, 1000);          /* count far beyond the 4-byte resource */
    memset(onset, 0, sizeof onset);
    wr32(onset, 1000);          /* onset entry count far beyond the resource */
    memset(&d, 0, sizeof d);
    add_res(&d, 0xac4aefcfu, 0xd18325ecu, cart, sizeof cart);
    add_res(&d, 0xf6e4f50au, 0x80b9a5a3u, chart, sizeof chart);
    add_res(&d, 0x78f6770du, 0x7ab40d39u, onset, sizeof onset);
    memset(&lx, 0, sizeof lx);
    memset(&ps, 0, sizeof ps);
    memset(&p, 0, sizeof p);
    rc = zf1_pron_init(&p, &d, &lx, &ps);
    if (rc != 0) { fprintf(stderr, "pron_tables: minimal cart rejected\n"); return 1; }
    if (p.ct.n != 0) { fprintf(stderr, "pron_tables: bad chartable count kept\n"); zf1_pron_free(&p); return 1; }
    if (p.nonset != 0) { fprintf(stderr, "pron_tables: bad onset count kept\n"); zf1_pron_free(&p); return 1; }
    if (zf1_pron_charclass(&p, 'A') != 'O') { fprintf(stderr, "pron_tables: charclass with no table failed\n"); zf1_pron_free(&p); return 1; }
    zf1_pron_free(&p);
    return 0;
}

/* Huge XML numeric attribute must saturate instead of overflowing signed long. */
static int test_frag_xml_overflow(void)
{
    zf_char xml[128];
    int n = 0;
    const char *pre = "<rate absspeed=\"";
    const char *post = "\">x</rate>";
    zf1_frags f;
    int rc, i;
    for (i = 0; pre[i]; i++) xml[n++] = (zf_char)(unsigned char)pre[i];
    for (i = 0; i < 40; i++) xml[n++] = '9';
    for (i = 0; post[i]; i++) xml[n++] = (zf_char)(unsigned char)post[i];
    xml[n] = 0;
    memset(&f, 0, sizeof f);
    rc = zf1_frags_build(&f, xml, -1, 1);
    if (rc != 0) { fprintf(stderr, "frag_xml_overflow: valid XML rejected\n"); return 1; }
    zf1_frags_free(&f);
    return 0;
}

/* OOM in zf1_frags_build must return an error instead of copying into a NULL buffer. */
static int test_frag_oom(void)
{
    zf_char text[] = {'a', 0};
    zf1_frags f;
    int rc;
    clear_fail();
    fail_malloc_at = 2;       /* 1 = zf_strndup buffer, 2 = build_nodes copy */
    rc = zf1_frags_build(&f, text, -1, 0);
    clear_fail();
    if (rc == 0) { fprintf(stderr, "frag_oom: build succeeded with NULL copy\n"); zf1_frags_free(&f); return 1; }
    zf1_frags_free(&f);
    memset(&f, 0, sizeof f);
    rc = zf1_frags_build(&f, text, -1, 0);
    if (rc != 0) { fprintf(stderr, "frag_oom: retry failed\n"); return 1; }
    zf1_frags_free(&f);
    return 0;
}

/* OOM in zf1_word_setpron must leave the word intact. */
static int test_word_setpron_oom(void)
{
    zf_word w;
    uint16_t ids[3] = {11, 22, 0};
    zf_word_init(&w);
    w.i278 = 0;
    clear_fail();
    fail_realloc_at = 1;
    zf1_word_setpron(&w, ids, 13, 1);
    clear_fail();
    if (w.nprons != 0 || w.prons != NULL || w.pron != NULL || w.cur_pron != -1 || w.i278 != 0) {
        fprintf(stderr, "word_setpron_oom: realloc failure changed word\n");
        zf_word_free(&w);
        return 1;
    }
    fail_malloc_at = 1;
    zf1_word_setpron(&w, ids, 13, 1);
    clear_fail();
    if (w.nprons != 0 || w.prons != NULL || w.pron != NULL || w.cur_pron != -1 || w.i278 != 0) {
        fprintf(stderr, "word_setpron_oom: strdup failure changed word\n");
        zf_word_free(&w);
        return 1;
    }
    zf1_word_setpron(&w, ids, 13, 1);
    if (w.nprons != 1 || !w.prons || !w.prons[0] || w.prons[0][0] != 11 || w.prons[0][1] != 22) {
        fprintf(stderr, "word_setpron_oom: normal insert failed\n");
        zf_word_free(&w);
        return 1;
    }
    zf_word_free(&w);
    return 0;
}

/* OOM while building local event lists must be reported by zf2_make_events. */
static int test_events_oom(void)
{
    zf2_voice v;
    Z2Sent s;
    Z2P p[1];
    Z2W w[1];
    zf2_events ev;
    int rc;
    memset(&v, 0, sizeof v);
    v.short_pause = -1;
    memset(&s, 0, sizeof s);
    memset(p, 0, sizeof p);
    memset(w, 0, sizeof w);
    p[0].id = 8;
    w[0].type = 0;
    w[0].pron_null = 1;
    w[0].frag = -1;
    s.v = &v;
    s.np = 1;
    s.p = p;
    s.nw = 1;
    s.w = w;
    memset(&ev, 0, sizeof ev);
    clear_fail();
    fail_realloc_at = 1;
    rc = zf2_make_events(&s, &ev);
    clear_fail();
    if (rc == 0) { fprintf(stderr, "events_oom: allocation failure swallowed\n"); zf2_events_free(&ev); return 1; }
    zf2_events_free(&ev);
    memset(&ev, 0, sizeof ev);
    rc = zf2_make_events(&s, &ev);
    if (rc != 0 || ev.n <= 0) { fprintf(stderr, "events_oom: normal event build failed\n"); zf2_events_free(&ev); return 1; }
    zf2_events_free(&ev);
    return 0;
}

/* OOM in zf1_netres_text must return NULL, not copy into a NULL output buffer. */
static int test_netres_oom(void)
{
    zf_char text[2] = {'x', 0};
    zf1_leaf leaf;
    zf1_netres res;
    zf_char *out;
    memset(&leaf, 0, sizeof leaf);
    memset(&res, 0, sizeof res);
    leaf.text = text;
    leaf.len = 1;
    res.nleaves = 1;
    res.leaves = &leaf;
    clear_fail();
    fail_malloc = 1;
    out = zf1_netres_text(&res);
    clear_fail();
    if (out) { fprintf(stderr, "netres_oom: allocation failure swallowed\n"); free(out); return 1; }
    out = zf1_netres_text(&res);
    if (!out || out[0] != 'x' || out[1] != 0) { fprintf(stderr, "netres_oom: normal join failed\n"); free(out); return 1; }
    free(out);
    return 0;
}

/* NULL error buffer must be accepted by eva_crf_load. */
static int test_evacrf_null_err(void)
{
    EvaCrf *m = eva_crf_load("/nonexistent/sapidroid_audit.BR2", NULL, 16);
    if (m) { eva_crf_free(m); fprintf(stderr, "evacrf_null_err: opened nonexistent file\n"); return 1; }
    return 0;
}

/* OOM in zf1_tn_segment must not write through a NULL segment array. */
static int test_tn_segment_oom(void)
{
    zf1_tn tn;
    zf1_tnseg *segs = NULL;
    zf_char text[] = {'a', 0};
    int n;
    memset(&tn, 0, sizeof tn);
    clear_fail();
    fail_realloc = 1;
    n = zf1_tn_segment(&tn, text, 1, NULL, &segs);
    clear_fail();
    if (n != 0 || segs != NULL) { fprintf(stderr, "tn_segment_oom: failure not reported safely\n"); free(segs); return 1; }
    return 0;
}

/* Two concurrent zf1_cart_predict calls must not share scratch state. */
static void make_min_cart(uint8_t *b, char outch)
{
    memset(b, 0, 104);
    wr32(b + 0, 24); wr32(b + 4, 2); wr32(b + 16, 4); b[20] = 'a';
    wr32(b + 24, 24); wr32(b + 28, 2); wr32(b + 40, 4); b[44] = (uint8_t)outch;
    wr32(b + 48, 1); wr32(b + 52, 1);
    wr32(b + 60, 1); wr32(b + 64, 1);
    wr32(b + 72, 8);
    wr32(b + 80, 24); wr32(b + 84, 1);
    wr16(b + 88, 0); wr16(b + 90, 1);
}
struct race_arg { zf1_cart *cart; char want; int bad; };
static void *cart_worker(void *p)
{
    struct race_arg *a = (struct race_arg *)p;
    zf_char w[2] = {'a', 0}, out[16];
    for (int i = 0; i < 50000; i++) {
        out[0] = 0;
        if (zf1_cart_predict(a->cart, w, out, 16) != 0 || out[0] != (zf_char)a->want || out[1] != 0) {
            a->bad = 1;
            break;
        }
    }
    return NULL;
}
static int test_cart_concurrent(void)
{
    uint8_t bx[104], by[104];
    zf1_cart cx, cy;
    struct race_arg a = {&cx, 'x', 0}, b = {&cy, 'y', 0};
    pthread_t t1, t2;
    make_min_cart(bx, 'x');
    make_min_cart(by, 'y');
    if (zf1_cart_init(&cx, bx, sizeof bx) != 0 || zf1_cart_init(&cy, by, sizeof by) != 0) {
        fprintf(stderr, "cart_concurrent: minimal cart rejected\n");
        return 1;
    }
    if (pthread_create(&t1, NULL, cart_worker, &a) != 0) return 1;
    if (pthread_create(&t2, NULL, cart_worker, &b) != 0) { pthread_join(t1, NULL); return 1; }
    pthread_join(t1, NULL);
    pthread_join(t2, NULL);
    if (a.bad || b.bad) { fprintf(stderr, "cart_concurrent: shared static state corrupted output\n"); return 1; }
    return 0;
}

/* Concurrent <pron sym> calls must not share the SAPI pronunciation scratch array. */
struct sapi_race_arg { const char *dat; int id; int bad; };
static const char *sapi_xml[2] = {"<pron sym=\"h ah l ow\">x</pron>", "<pron sym=\"s iy\">y</pron>"};
static void *sapi_pron_worker(void *arg)
{
    struct sapi_race_arg *a = (struct sapi_race_arg *)arg;
    zf1_engine *e = zf1_open(a->dat);
    int i;
    if (!e) { a->bad = 1; return NULL; }
    for (i = 0; i < 20000; i++) {
        zf_sentence s;
        int n;
        if (zf1_speak_utf8(e, sapi_xml[a->id], 1) < 0) { a->bad = 2; break; }
        n = zf1_next_sentence(e, &s);
        if (n != 1 || s.nwords <= 1 || !s.words[1].pron) { a->bad = 3; if (n == 1) zf_sentence_free(&s); break; }
        if (a->id == 0 && zf_strcmp_a(s.words[1].pron, "H AH - L OW") != 0) { a->bad = 4; zf_sentence_free(&s); break; }
        if (a->id == 1 && zf_strcmp_a(s.words[1].pron, "S IY") != 0) { a->bad = 5; zf_sentence_free(&s); break; }
        zf_sentence_free(&s);
    }
    zf1_close(e);
    return NULL;
}
static int test_sapi_pron_concurrent(void)
{
    char path[1024];
    const char *dir = getenv("TTS_BENCH_ONECORE_DIR");
    struct sapi_race_arg a, b;
    pthread_t t1, t2;
    FILE *f;
    if (!dir || !dir[0]) dir = "/tmp/sd-voices/voice";
    snprintf(path, sizeof path, "%s/MSTTSLocEnUS.dat", dir);
    f = fopen(path, "rb");
    if (!f) return 0;   /* voice data is optional for host tests */
    fclose(f);
    a.dat = path; a.id = 0; a.bad = 0;
    b.dat = path; b.id = 1; b.bad = 0;
    if (pthread_create(&t1, NULL, sapi_pron_worker, &a) != 0) return 1;
    if (pthread_create(&t2, NULL, sapi_pron_worker, &b) != 0) { pthread_join(t1, NULL); return 1; }
    pthread_join(t1, NULL);
    pthread_join(t2, NULL);
    if (a.bad || b.bad) { fprintf(stderr, "sapi_pron_concurrent: shared scratch corrupted pronunciation (bad=%d,%d)\n", a.bad, b.bad); return 1; }
    return 0;
}

/* Symbol offsets in the CART tables are word (UTF-16) indexes into the pool, as the
 * v0.12.0 reader used (pool + 2 * offset). A byte-offset reader loses the letter match
 * and every out-of-vocabulary word falls back to spelling. */
static void make_word_offset_cart(uint8_t *b)
{
    memset(b, 0, 128);
    wr32(b + 0, 40); wr32(b + 4, 2);
    wr32(b + 8, 0); wr32(b + 12, 2);          /* letter symbol 1 is at pool word 2 */
    wr32(b + 16, 16);
    wr16(b + 20 + 4, 'a');
    wr32(b + 40, 24); wr32(b + 44, 2);
    wr32(b + 48, 0); wr32(b + 52, 0);
    wr32(b + 56, 4);
    wr16(b + 60, 'x');                         /* output symbol 1 is "x" */
    wr32(b + 64, 1); wr32(b + 68, 1);          /* mat0 at 72 */
    wr32(b + 76, 1); wr32(b + 80, 1);          /* mat1 at 84 */
    wr32(b + 88, 8); wr32(b + 92, 0);          /* qd section, nqd = 0 */
    wr32(b + 96, 24); wr32(b + 100, 1);        /* tree 1: root is a leaf, label 1 */
    wr16(b + 104, 0); wr16(b + 106, 1);
}
static int test_cart_word_offsets(void)
{
    uint8_t b[128];
    zf1_cart c;
    zf_char w[2] = {'a', 0}, out[16];
    make_word_offset_cart(b);
    if (zf1_cart_init(&c, b, sizeof b) != 0) { fprintf(stderr, "cart_word_offsets: init rejected\n"); return 1; }
    out[0] = 0;
    if (zf1_cart_predict(&c, w, out, 16) != 0 || out[0] != 'x' || out[1] != 0) {
        fprintf(stderr, "cart_word_offsets: word offset not resolved (out=\"%s\")\n", (const char *)out);
        return 1;
    }
    return 0;
}

/* A leaf record at the very end of the leaf table (no slack bytes after it) must be
 * accepted: the record is n 4-byte cells, so the end index is idx*4 + 4*n. */
static void make_leaf_end_cart(uint8_t *b)
{
    memset(b, 0, 160);
    wr32(b + 0, 40); wr32(b + 4, 2);
    wr32(b + 8, 0); wr32(b + 12, 2);
    wr32(b + 16, 16);
    wr16(b + 20 + 4, 'a');
    wr32(b + 40, 24); wr32(b + 44, 2);
    wr32(b + 48, 0); wr32(b + 52, 0);
    wr32(b + 56, 4);
    wr16(b + 60, 'x');
    wr32(b + 64, 1); wr32(b + 68, 1);
    wr32(b + 72, 2);                           /* mat0 bit 1 set: v = 1 -> true */
    wr32(b + 76, 1); wr32(b + 80, 1);
    wr32(b + 88, 10); wr32(b + 92, 1);         /* qd section, nqd = 1 */
    wr16(b + 96, 0);                           /* qd[0] = letters, steps 0, matrix 0 */
    wr32(b + 98, 30);                          /* tree 1 section, 30 bytes */
    wr32(b + 102, 2);                          /* nnodes = 2 */
    wr16(b + 106, 1); wr16(b + 108, 0);        /* node 0: one branch, q at 0 */
    wr16(b + 110, 0); wr16(b + 112, 0x400);    /* node 1: terminal, leaf index 0 */
    wr32(b + 114, 4);                          /* nleaf = 4 bytes: one record, no slack */
    wr16(b + 118, 0x0041); wr16(b + 120, 0x0001);   /* label 1, n = 1, weight 1 */
    wr32(b + 122, 2);                          /* nq = 2 */
    wr16(b + 126, 0x6000);                     /* op 3, len 0, qd 0: true -> res = 1 */
}
static int test_cart_leaf_at_end(void)
{
    uint8_t b[160];
    zf1_cart c;
    zf_char w[2] = {'a', 0}, out[16];
    make_leaf_end_cart(b);
    if (zf1_cart_init(&c, b, sizeof b) != 0) { fprintf(stderr, "cart_leaf_at_end: init rejected\n"); return 1; }
    out[0] = 0;
    if (zf1_cart_predict(&c, w, out, 16) != 0 || out[0] != 'x' || out[1] != 0) {
        fprintf(stderr, "cart_leaf_at_end: last leaf record rejected (out=\"%s\")\n", (const char *)out);
        return 1;
    }
    return 0;
}

struct test_case { const char *name; int (*fn)(void); };
static const struct test_case cases[] = {
    {"cart_truncated", test_cart_truncated},
    {"wb_truncated", test_wb_truncated},
    {"pron_tables", test_pron_tables},
    {"frag_xml_overflow", test_frag_xml_overflow},
    {"frag_oom", test_frag_oom},
    {"word_setpron_oom", test_word_setpron_oom},
    {"events_oom", test_events_oom},
    {"evacrf_null_err", test_evacrf_null_err},
    {"tn_segment_oom", test_tn_segment_oom},
    {"cart_word_offsets", test_cart_word_offsets},
    {"cart_leaf_at_end", test_cart_leaf_at_end},
    {"cart_concurrent", test_cart_concurrent},
    {"netres_oom", test_netres_oom},
    {"sapi_pron_concurrent", test_sapi_pron_concurrent},
};

int main(int argc, char **argv)
{
    size_t i;
    int bad = 0;
    if (argc > 1) {
        for (i = 0; i < sizeof cases / sizeof cases[0]; i++)
            if (!strcmp(cases[i].name, argv[1])) return cases[i].fn();
        fprintf(stderr, "unknown test %s\n", argv[1]);
        return 2;
    }
    for (i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        int r = cases[i].fn();
        if (r) { fprintf(stderr, "FAIL %s\n", cases[i].name); bad = 1; }
    }
    if (!bad) printf("zf_audit_test: ok\n");
    return bad;
}
