/* Hardening test for zf1_poly.c / zf1_fst.c loader and error paths: corrupt offsets and OOM.
 * Build with ASan/UBSan and --wrap=malloc,--wrap=realloc:
 *   cc -std=c99 -O1 -g -fsanitize=address,undefined -Iengine \
 *      -ffunction-sections -fdata-sections -Wl,--gc-sections \
 *      -Wl,--wrap=malloc,--wrap=realloc engine/tests/zf1_loader_hardening_host_test.c \
 *      engine/zf1_poly.c engine/zf1_lex.c engine/zf1_util.c engine/zf1_fst.c -lm \
 *      -o /tmp/zf1_loader_hardening_host_test
 */
#include "zf1_pos.h"
#include "zf1_fst.h"
#include "zf1_int.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fail_malloc, fail_realloc;
void *__real_malloc(size_t);
void *__real_realloc(void *, size_t);
void *__wrap_malloc(size_t n) { return fail_malloc ? NULL : __real_malloc(n); }
void *__wrap_realloc(void *p, size_t n) { return fail_realloc ? NULL : __real_realloc(p, n); }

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
#undef RUN
    if (bad) { fprintf(stderr, "zf1_loader_hardening_host_test: FAILED\n"); return 1; }
    if (!which) fprintf(stderr, "zf1_loader_hardening_host_test: ok\n");
    return 0;
}
