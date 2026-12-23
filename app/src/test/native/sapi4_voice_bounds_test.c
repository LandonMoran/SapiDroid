/* Malformed SAPI 4 voice streams must be rejected without out-of-bounds reads, leaks or dangling outputs.
 * Build: cc -std=c99 -O2 -D_DEFAULT_SOURCE -Iapp/src/main/cpp/sapi4/lib -Iapp/src/main/cpp/sapi4/src
 *   -Iapp/src/main/cpp/sapi4/port -ffunction-sections -fdata-sections app/src/test/native/sapi4_voice_bounds_test.c
 *   app/src/main/cpp/sapi4/src/senone.c app/src/main/cpp/sapi4/src/vload.c app/src/main/cpp/sapi4/src/unitsel.c
 *   -Wl,--gc-sections -lm -o /tmp/sapi4_voice_bounds_test (run with ASan/UBSan and -fno-sanitize=alignment). */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "unitsel.h"
#include "crt_vc.h"
#include "vcrt.h"

/* ---- minimal in-memory stream/CRT layer so the loaders can be driven directly ---- */
typedef struct FStream { const uint8_t *data; uint32_t len, pos; } FStream;
static FStream f_tree, f_alt, f_name;
uint8_t *decomp_image_base = NULL;
uint32_t decomp_image_size = 0;
void **decomp_ptr_slots = NULL;

static uint8_t dll_stateid[] = "STATEID", dll_sil[] = "SIL", dll_hash[] = "#", dll_zero[64];
void *decomp_dll_data(uint32_t addr) {
    if (addr == 0x6371c018u) return dll_stateid;
    if (addr == 0x6371c010u) return dll_sil;
    if (addr == 0x6371c07cu) return dll_hash;
    return dll_zero;
}
void *vc_malloc(size_t n) { return malloc(n); }
void vc_free(void *p) { free(p); }
void *vc_realloc(void *p, size_t n) { return realloc(p, n); }
void *vc_calloc(size_t n, size_t s) { return calloc(n, s); }
void *calloc_n(uint32_t n, uint32_t size) { return n ? calloc(n, size) : NULL; }
int vc_strcmp(const char *a, const char *b) { return strcmp(a, b); }
int vc_strnicmp(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; i++) {
        unsigned char ca = (unsigned char)a[i], cb = (unsigned char)b[i];
        if (ca >= 'A' && ca <= 'Z') ca += 32;
        if (cb >= 'A' && cb <= 'Z') cb += 32;
        if (ca != cb) return (int)ca - (int)cb;
        if (!ca) return 0;
    }
    return 0;
}
int32_t vc_atoi(const char *s) { return (int32_t)strtol(s, NULL, 10); }
int vc_MultiByteToWideChar_cp1252(const uint8_t *s, int n, uint16_t *d) {
    for (int i = 0; i < n; i++) d[i] = s[i];
    return n;
}
static int wide_eq(const uint16_t *w, const char *s) {
    int i = 0;
    for (; s[i]; i++) if (w[i] != (uint8_t)s[i]) return 0;
    return w[i] == 0;
}
int32_t vc_stg_open_stream(void *stg, const uint16_t *name, void **stm) {
    if (stm) *stm = NULL;
    if (!stg || !name || !stm) return (int32_t)0x80030002u;
    if (wide_eq(name, "TreeImage")) { *stm = &f_tree; return 0; }
    if (wide_eq(name, "AltUnits")) { *stm = &f_alt; return 0; }
    if (wide_eq(name, "VcHeader")) { *stm = &f_name; return 0; }
    return (int32_t)0x80030002u;
}
int32_t vc_stm_size(void *stm, uint32_t *size) {
    if (!stm || !size) return (int32_t)0x80030002u;
    *size = ((FStream *)stm)->len;
    return 0;
}
int32_t vc_stm_read(void *stm, void *buf, uint32_t n, uint32_t *got) {
    FStream *s = stm;
    if (got) *got = 0;
    if (!s) return (int32_t)0x80030002u;
    uint32_t k = s->pos < s->len ? s->len - s->pos : 0;
    if (k > n) k = n;
    if (k && buf) memcpy(buf, s->data + s->pos, k);
    s->pos += k;
    if (got) *got = k;
    return 0;
}
uint32_t vc_com_release(void *obj) { (void)obj; return 0; }

/* phone table used by the loader checks */
static const char *pet_names[] = { "SIL", "#", "AA" };
static void *pet_items[3];
static NamedTable pet;
int32_t named_index(const NamedTable *t, const char *key) {
    (void)t;
    for (int i = 0; i < 3; i++) if (!strcmp(pet_names[i], key)) return i;
    return -1;
}
GPTR(void) named_item(const NamedTable *t, int i) {
    (void)t;
    return i >= 0 && i < 3 ? (GPTR(void))(void *)pet_items[i] : (GPTR(void))0;
}
int32_t tree_query(const SenoneTree *t, TreeQuery *q) { (void)t; (void)q; return -1; }
int32_t senone_tree_load_old(void *stg, const char *name, const void *ps, GPTR(SenoneTree) *out) {
    (void)stg; (void)name; (void)ps;
    if (out) *out = 0;
    return -1;
}
int32_t prefix_cmp(const char *a, const char *b, int32_t *n) { (void)a; (void)b; (void)n; return -1; }
int array_lacks(int16_t v, int32_t n, const int16_t *a) { (void)v; (void)n; (void)a; return 0; }
VecArray *vecarray_ctor(VecArray *a) { return a; }
int vecarray_init(VecArray *a, int n, int cap, int step) { (void)a; (void)n; (void)cap; (void)step; return 0; }
void vecarray_destroy(VecArray *a) { (void)a; }
int32_t vecarray_append(VecArray *a, int32_t i, int32_t x) { (void)a; (void)i; (void)x; return 0; }
int32_t lattice_viterbi(VecArray *a, uint32_t fn) { (void)a; (void)fn; return 0; }

static void put32be(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v;
}

static void test_alt_parse(void) {
    GPTR(AltBucket) out[2] = { 0, 0 };
    /* truncated bucket header, negative count and oversized count */
    assert(alt_parse("\x01\x00", 2, 1, out) == -1 && out[0] == 0);
    int32_t neg = -1;
    assert(alt_parse((const char *)&neg, 4, 1, out) == -1 && out[0] == 0);
    int32_t huge = 0x7fffffff;
    assert(alt_parse((const char *)&huge, 4, 1, out) == -1 && out[0] == 0);
    /* rule run overruns: key NUL missing, flag missing, argument count overrun, negative units */
    static const uint8_t no_nul[] = { 1, 0, 0, 0, 'A' };
    assert(alt_parse((const char *)no_nul, sizeof no_nul, 1, out) == -1 && out[0] == 0);
    static const uint8_t no_flag[] = { 1, 0, 0, 0, 'A', 0 };
    assert(alt_parse((const char *)no_flag, sizeof no_flag, 1, out) == -1 && out[0] == 0);
    static const uint8_t bad_arg[] = { 1, 0, 0, 0, 'A', 0, 4, 5, 0, 0, 0, 0 };
    assert(alt_parse((const char *)bad_arg, sizeof bad_arg, 1, out) == -1 && out[0] == 0);
    static const uint8_t bad_tail[] = { 1, 0, 0, 0, 'A', 0, 0, 0, 0, 'T' };
    assert(alt_parse((const char *)bad_tail, sizeof bad_tail, 1, out) == -1 && out[0] == 0);
    /* valid one-rule bucket: count 1, key "A", flags 0, 0 units, empty tail */
    static const uint8_t ok[] = { 1, 0, 0, 0, 'A', 0, 0, 0, 0, 0 };
    assert(alt_parse((const char *)ok, sizeof ok, 1, out) == 0 && out[0] != NULL);
    AltBucket *b = out[0];
    assert(b->first_id == 0 && b->count == 1);
    assert(!strcmp(b->keys[0], "A") && b->nunits[0] == 0 && !strcmp(b->tails[0], ""));
    vc_free((void *)b->keys); vc_free((void *)b->units); vc_free((void *)b->tails); vc_free((void *)b->flags);
    vc_free((void *)b->nleft); vc_free((void *)b->nright); vc_free((void *)b->left); vc_free((void *)b->right);
    vc_free((void *)b->nunits); vc_free(b);
    /* null output and zero buckets */
    assert(alt_parse((const char *)ok, sizeof ok, 1, NULL) == -1);
    assert(alt_parse(NULL, 0, 0, out) == 0);
    /* truncated AltUnits stream through the loader */
    static const uint8_t short_alt[] = { 1, 0 };
    f_alt.data = short_alt; f_alt.len = sizeof short_alt; f_alt.pos = 0;
    GPTR(AltRules) rules = (GPTR(AltRules))(void *)0x1;
    static const uint16_t name[] = { 'A','l','t','U','n','i','t','s',0 };
    alt_units_load((void *)1, name, 2, &rules);
    assert(rules == 0);
    rules = (GPTR(AltRules))(void *)0x1;
    alt_units_load(NULL, name, 2, &rules);
    assert(rules == 0);
}

static void test_header_load(void) {
    uint8_t buf[128];
    put32be(buf, 0x40);              /* block size v */
    put32be(buf + 4, 4);             /* right_base */
    memcpy(buf + 8, "test", 5);
    put32be(buf + 13, 0);            /* count */
    for (int i = 0; i < 5; i++) put32be(buf + 17 + 4 * i, 0);
    GPTR(SenoneHeader) h = (GPTR(SenoneHeader))(void *)0x1;
    f_tree.data = buf; f_tree.len = 0; f_tree.pos = 0;
    SenoneTree t;
    memset(&t, 0, sizeof t);
    assert(senone_header_load(&f_tree, &t, &h) < 0 && h == 0);
    /* every truncation must fail and clear *out */
    for (uint32_t n = 0; n < 37; n++) {
        h = (GPTR(SenoneHeader))(void *)0x1;
        f_tree.data = buf; f_tree.len = n; f_tree.pos = 0;
        memset(&t, 0, sizeof t);
        assert(senone_header_load(&f_tree, &t, &h) < 0);
        assert(h == 0);
    }
    /* absurd counts/base must fail without large allocations */
    uint8_t bad[128];
    memcpy(bad, buf, sizeof bad);
    put32be(bad + 13, 0x7fffffff);   /* count */
    h = (GPTR(SenoneHeader))(void *)0x1;
    f_tree.data = bad; f_tree.len = sizeof bad; f_tree.pos = 0;
    memset(&t, 0, sizeof t);
    assert(senone_header_load(&f_tree, &t, &h) < 0 && h == 0);
    memcpy(bad, buf, sizeof bad);
    put32be(bad + 4, 0xffffffffu);   /* right_base */
    h = (GPTR(SenoneHeader))(void *)0x1;
    f_tree.data = bad; f_tree.len = sizeof bad; f_tree.pos = 0;
    memset(&t, 0, sizeof t);
    assert(senone_header_load(&f_tree, &t, &h) < 0 && h == 0);
    /* valid minimal header loads and frees */
    h = 0;
    f_tree.data = buf; f_tree.len = sizeof buf; f_tree.pos = 0;
    memset(&t, 0, sizeof t);
    assert(senone_header_load(&f_tree, &t, &h) == 0 && h != 0);
    assert(h->count == 0 && h->right_base == 4 && h->bit_offset == 0);
    vc_free(h);
}

static void test_tree_load(void) {
    memset(pet_items, 0, sizeof pet_items);
    for (int i = 0; i < 3; i++) pet_items[i] = (void *)pet_names[i];
    memset(&pet, 0, sizeof pet);
    pet.items = pet_items;
    pet.count = 3;
    pet.nzero = 2;
    GPTR(SenoneTree) tree = (GPTR(SenoneTree))(void *)0x1;
    /* missing/empty stream */
    f_tree.data = NULL; f_tree.len = 0; f_tree.pos = 0;
    assert(senone_tree_load((void *)1, "TreeImage", &pet, &tree) < 0 && tree == 0);
    /* random/truncated streams must fail safely under ASan/UBSan */
    uint32_t seed = 0x12345678u;
    uint8_t buf[192];
    for (int iter = 0; iter < 300; iter++) {
        seed = seed * 1103515245u + 12345u;
        int len = (int)(seed % sizeof buf);
        for (int i = 0; i < len; i++) {
            seed = seed * 1103515245u + 12345u;
            buf[i] = (uint8_t)(seed >> 16);
        }
        f_tree.data = buf; f_tree.len = (uint32_t)len; f_tree.pos = 0;
        tree = (GPTR(SenoneTree))(void *)0x1;
        int32_t hr = senone_tree_load((void *)1, "TreeImage", &pet, &tree);
        if (hr >= 0) { assert(tree != NULL); }
        else assert(tree == 0);
    }
    /* oversized header counts inside a stream */
    uint8_t bad[128] = { 0 };
    put32be(bad, 0x40); put32be(bad + 4, 4); memcpy(bad + 8, "x", 2);
    put32be(bad + 10, 0x7fffffff);
    f_tree.data = bad; f_tree.len = sizeof bad; f_tree.pos = 0;
    tree = (GPTR(SenoneTree))(void *)0x1;
    assert(senone_tree_load((void *)1, "TreeImage", &pet, &tree) < 0 && tree == 0);
}

static void test_unitsel_bounds(void) {
    /* spanning lookup must not read table[n] when x is past the last bucket */
    AltBucket b0, b1;
    memset(&b0, 0, sizeof b0); memset(&b1, 0, sizeof b1);
    static const int16_t u0[1] = { 3 }, u1[1] = { 7 };
    static const char *t0[1] = { "" }, *t1[1] = { "" };
    static const int16_t n0[1] = { 0 }, n1[1] = { 0 };
    const int16_t *us[2] = { u0, u1 };
    const AltBucket *buckets[2];
    b0.first_id = 0; b0.count = 1; b0.tails = (GPTR(GPTR(const char)))t0;
    b0.nunits = (GPTR(const int16_t))n0; b0.units = (GPTR(GPTR(const int16_t)))us;
    b1.first_id = 1; b1.count = 1; b1.tails = (GPTR(GPTR(const char)))t1;
    b1.nunits = (GPTR(const int16_t))n1; b1.units = (GPTR(GPTR(const int16_t)))(us + 1);
    buckets[0] = &b0; buckets[1] = &b1;
    GPTR(const char) tail = 0;
    int32_t nrule = -1;
    const int16_t *span = unit_span_lookup(0, 2, buckets, &tail, &nrule);
    assert(span == u0 && nrule == 0 && tail != NULL);
    assert(unit_span_lookup(1000, 2, buckets, NULL, &nrule) == NULL);
    assert(unit_span_lookup(-1, 2, buckets, &tail, &nrule) == NULL);
    assert(unit_span_lookup(0, 0, buckets, &tail, &nrule) == NULL);
    assert(unit_span_lookup(0, 2, NULL, &tail, &nrule) == NULL);

    /* unit_select must not read the slot after the last PhoneIn */
    UnitStage u;
    memset(&u, 0, sizeof u);
    u.tree = 0; u.tree_mode = 1; u.sil_phone = 0; u.cap = 1;
    u.phone_names = &pet;
    u.recs = (GPTR(UnitRec))vc_malloc(sizeof(UnitRec));
    u.ids = (GPTR(int16_t))vc_malloc(2);
    u.senones = (GPTR(int16_t))vc_malloc(2);
    assert(u.recs && u.ids && u.senones);
    PhoneIn *ph = (PhoneIn *)vc_malloc(sizeof(PhoneIn));
    assert(ph);
    memset(ph, 0, sizeof *ph);
    strcpy(ph->name, "AA");
    unit_select(&u, (const char *)ph, 1);
    assert(u.ids[0] == 2);
    vc_free(ph);
    vc_free(u.recs); vc_free(u.ids); vc_free(u.senones);

    /* invalid prosody/lattice arguments must fail cleanly */
    PhoneIn one;
    memset(&one, 0, sizeof one);
    UnitOutBuf out = { 0, 0 };
    int32_t last = 0;
    assert(unit_prosody(NULL, &one, 1, &last, 0, &out) < 0);
    assert(unit_prosody(&u, NULL, 1, &last, 0, &out) < 0);
    assert(unit_prosody(&u, &one, 0, &last, 0, &out) < 0);
    assert(lattice_match(NULL, NULL, 1, NULL, 0, NULL, NULL) == 0);
    assert(unit_lattice_apply(NULL, NULL, NULL, 1, NULL, NULL) == 1);
    assert(unit_lattice(NULL, NULL, NULL) == 0);
}

int main(void) {
    test_alt_parse();
    test_header_load();
    test_tree_load();
    test_unitsel_bounds();
    puts("sapi4_voice_bounds_test: ok");
    return 0;
}
