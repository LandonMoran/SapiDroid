#include "containers.h"
#include "crt_vc.h"
#include "vcrt.h"
#include "x87.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

LAYOUT(NamedTable, count, 0x24);
LAYOUT(HashTable, moved, 0x18);
LAYOUT(HashTable, probes, 0x10);
LAYOUT(IntVec, data, 0x0c);
LAYOUT(VecArray, items, 0x10);
LAYOUT(Blob, bytes, 0x10);

int hash_lookup(HashTable *t, const char *key, int32_t *out) {
    if (!t || !key || !out) return -1;
    uint32_t h = 0;
    int k = -1;
    const char *p = key;
    signed char ch = (signed char)*p;
    do {
        h += (uint32_t)(int32_t)ch << (k & 15);
        k--;
        ch = (signed char)*++p;
    } while (ch);
    t->lookups++;
    if (!t->entries || !t->size) { *out = 0; return -1; }
    for (uint32_t probes = 0;; probes++) {
        if (!t->size || probes >= t->size) break;
        h %= t->size;
        const HashEntry *e = GP(const HashEntry, t->entries) + h;
        if (!e->key) break;
        if (vc_strcmp(GP(const char, e->key), key) == 0) {
            *out = e->value;
            return 0;
        }
        h++;
        t->probes++;
    }
    *out = (int32_t)h;
    return -1;
}

int named_index(const NamedTable *t, const char *key) {
    int32_t v;
    if (hash_lookup(GP(HashTable, t->names), key, &v)) return -1;
    return v;
}

GPTR(void) named_item(const NamedTable *t, int i) {
    if (!t || i < 0 || i >= t->count) return 0;
    return GP(GPTR(void), t->items)[i];
}

int prefix_cmp(const char *a, const char *b, int32_t *n) {
    int la = (int)strlen(a), lb = (int)strlen(b);
    if (lb > la) return -1;
    if (lb < la) la = lb;
    *n = la;
    return vc_memcmp(a, b, (size_t)(uint32_t)la);
}

IntVec *intvec_ctor(IntVec *v) {
    v->cap = 0;
    v->data = 0;
    v->count = 0;
    v->step = 10;
    return v;
}

void intvec_free_data(IntVec *v) {
    if (v->data) vc_free(GP(void, v->data));
}

int intvec_reserve(IntVec *v, int n, int step) {
    if (!v) return -1;
    if (n > v->cap) {
        if (n < 0 || (uint64_t)(uint32_t)n * 4u > SIZE_MAX) return -1;
        void *np = vc_realloc(GP(void, v->data), (size_t)(uint32_t)n * 4u);
        if (!np) return -1;
        GPSET(v->data, (int32_t *)np);
        v->cap = n;
    }
    v->step = step > 0 ? step : 10;
    return 0;
}

VecArray *vecarray_ctor(VecArray *a) {
    memset(a, 0, sizeof *a);   // (a 0.0f and four zero words)
    return a;
}

void vecarray_destroy(VecArray *a) {
    for (int i = 0; i < a->count; i++) {
        IntVec *v = GP(IntVec, GP(GPTR(IntVec), a->items)[i]);
        if (!GP(GPTR(IntVec), a->items)[i]) continue;
        intvec_free_data(v);
        vc_free(v);
    }
    if (a->items) vc_free(GP(void, a->items));
    if (a->result) vc_free(GP(void, a->result));
}

int vecarray_init(VecArray *a, int n, int cap, int step) {
    if (!a) return -1;
    a->count = n;
    if (n < 0) { a->count = 0; return -1; }
    GPTR(IntVec) *items = n ? vc_malloc((size_t)(uint32_t)n * sizeof(GPTR(IntVec))) : NULL;
    GPSET(a->items, items);
    if (n && !items) { a->count = 0; return -1; }
    for (int i = 0; i < a->count; i++) {
        IntVec *v = vc_malloc(sizeof(IntVec));
        GPSET(items[i], v ? intvec_ctor(v) : NULL);
        if (!items[i]) {
            a->count = i;
            return -1;
        }
        if (intvec_reserve(GP(IntVec, items[i]), cap, step) < 0) {
            a->count = i + 1;
            return -1;
        }
    }
    return 0;
}

int blob_copy80(const void *src, Blob *out) {
    if (!src || !out) return 0;
    void *d = vc_malloc(0x50);
    GPSET(out->data, d);
    if (!d) { out->bytes = 0; out->type = 4; return 0; }
    out->bytes = 0x50;
    memcpy(d, src, (size_t)out->bytes);
    out->type = 4;
    return 1;
}

int32_t intvec_append(IntVec *v, int32_t x) {
    if (!v || v->count < 0) return -1;
    if (v->count >= v->cap) {
        int add = v->step > 0 ? v->step : 10;
        if (v->cap > INT32_MAX - add) return -1;
        if (intvec_reserve(v, v->cap + add, v->step) < 0) return -1;
    }
    if (!GP(int32_t, v->data)) return -1;
    GP(int32_t, v->data)[v->count] = x;
    return v->count++;
}

int32_t vecarray_append(VecArray *a, int32_t i, int32_t x) {
    if (!a || !a->items || i > a->count || i < 0) return -1;
    IntVec *v = GP(IntVec, GP(GPTR(IntVec), a->items)[i]);
    if (!v) return -1;
    if (intvec_append(v, x) < 0) return -1;
    return 0;
}

double lattice_cost(int32_t a, int32_t b) { return a == b ? 0.0 : 1.0; }

int array_lacks(int16_t v, int32_t n, const int16_t *a) {
    for (int32_t i = 0; i < n; i++)
        if (a[i] == v) return 0;
    return 1;
}

static double cost(uint32_t fn, int32_t a, int32_t b) {
    if (CODEADDR(fn) == 0x63685d00) return lattice_cost(a, b);
    return lattice_cost_other(fn, a, b);
}

int32_t lattice_viterbi(VecArray *a, uint32_t fn) {
    if (fn) a->cost_fn = fn;
    int32_t ret = -1;
    GPTR(IntVec) const *items = GP(GPTR(IntVec), a->items);
#define ITEM(t) GP(IntVec, items[t])
    int32_t n0 = ITEM(0)->count, mx = n0 ? n0 : 1, total = mx;
    for (int32_t t = 1; t < a->count; t++) {
        int32_t c = ITEM(t)->count ? ITEM(t)->count : 1;
        if (c > mx) mx = c;
        total += c;
    }
    float *score = vc_calloc((size_t)(uint32_t)total, 4);
    int32_t *back = vc_calloc((size_t)(uint32_t)total, 4);
    GPTR(float) *S = vc_malloc((size_t)(uint32_t)a->count * sizeof(GPTR(float)));
    GPTR(int32_t) *B = vc_malloc((size_t)(uint32_t)a->count * sizeof(GPTR(int32_t)));
    if (!S || !score || !B || !back) goto done;
    GPSET(S[0], score);
    GPSET(B[0], back);
    int32_t n = n0, off = n0 ? n0 : 1, best = 0;
    for (int32_t t = 1; t < a->count; t++) {
        int32_t prevn = n;
        const IntVec *cur = ITEM(t);
        n = cur->count;
        GPSET(S[t], score + off);
        GPSET(B[t], back + off);
        off += n ? n : 1;
        for (int32_t j = 0; j < n; j++) {
            for (int32_t k = 0; k < prevn; k++) {
                const IntVec *prev = ITEM(t - 1);
                if (GP(int32_t, prev->data)[k] == 0) continue;
                double c = cost(a->cost_fn, GP(int32_t, prev->data)[k], GP(int32_t, ITEM(t)->data)[j]);
                double v = c + GP(float, S[t - 1])[k];
                float *s = GP(float, S[t]) + j;
                if (!x87_jae(v, *s)) {
                    *s = (float)v;
                    GP(int32_t, B[t])[j] = k;
                }
            }
            if (!x87_je(0.0, a->beam) && !x87_jbe(GP(float, S[t])[j], a->beam))
                GP(int32_t, ITEM(t)->data)[j] = 0;
        }
    }
    {
        const float *last = GP(float, S[a->count - 1]);
        double st = last[0];
        for (int32_t i = 1; i < n; i++)
            if (!x87_jbe(st, last[i])) { best = i; st = last[i]; }
    }
    int32_t *res = vc_calloc((size_t)(uint32_t)a->count, 4);
    GPSET(a->result, res);
    if (!res) goto done;
    {
        int32_t c = a->count;
        const IntVec *lastv = ITEM(c - 1);
        res[c - 1] = best >= lastv->count ? 0 : GP(int32_t, lastv->data)[best];
        int32_t pick = best;
        for (int32_t t = c - 2; t >= 0; t--) {
            if (ITEM(t + 1)->count != 0) {
                pick = GP(int32_t, B[t + 1])[pick];
                best = pick;
            } else {
                int32_t m = ITEM(t)->count;
                const float *sc = GP(float, S[t]);
                double st = sc[0];
                if (m > 1) {
                    for (int32_t i = 1; i < m; i++)
                        if (!x87_jbe(st, sc[i])) { best = i; st = sc[i]; }
                    pick = best;
                }
            }
            const IntVec *v = ITEM(t);
            res[t] = pick >= v->count ? 0 : GP(int32_t, v->data)[pick];
        }
    }
    ret = 0;
done:
    if (S) vc_free(S);
    if (score) vc_free(score);
    if (B) vc_free(B);
    if (back) vc_free(back);
    return ret;
#undef ITEM
}

// ------------------------------------------------------------------ building the tables (voice loading)

void *calloc_n(uint32_t n, uint32_t size) { return n ? vc_calloc(n, size) : NULL; }

char *str_dup0(const char *s) {
    size_t n;
    char *p;
    if (!s) return NULL;
    n = strlen(s) + 1u;
    if (n > UINT32_MAX) return NULL;
    p = calloc_n(1, (uint32_t)n);
    if (!p) return NULL;
    memcpy(p, s, n);
    return p;
}

int32_t next_prime(int32_t n) {
    if (n < 2) n = 2;
    for (int64_t m = n; m <= INT32_MAX; m++) {
        int64_t r = x87_ftol(sqrt((double)m)), d = 2;
        if (r >= 2)
            while (m % d != 0 && ++d <= r) {}
        if (d > r) return (int32_t)m;
    }
    return -1;
}

HashTable *hash_new(int32_t n) {
    if (n < 0 || (int64_t)n * 2 > INT32_MAX) return NULL;
    HashTable *t = calloc_n(1, sizeof(HashTable));
    if (!t) return NULL;
    int32_t prime = next_prime(n * 2);
    if (prime < 2) { vc_free(t); return NULL; }
    t->size = (uint32_t)prime;
    t->count = 0;
    GPSET(t->entries, (HashEntry *)calloc_n(t->size, sizeof(HashEntry)));
    if (!t->entries) { vc_free(t); return NULL; }
    return t;
}

int hash_add(HashTable *t, const char *key, int32_t value) {
    if (!t || !key || !t->entries) return -1;
    int32_t slot;
    if (hash_lookup(t, key, &slot)) {
        if (slot < 0 || (uint32_t)slot >= t->size) return -1;
        GPSET(GP(HashEntry, t->entries)[slot].key, key);
        GP(HashEntry, t->entries)[slot].value = value;
        t->count++;
        return 0;
    }
    return slot == value ? 0 : -1;
}

int hash_add_grow(HashTable *t, const char *key, int32_t value) {
    if (!t || !key) return 0;
    uint32_t old = t->size;
    if (t->count >= 0 && (uint64_t)(uint32_t)t->count * 2u >= old) {
        int64_t want = (int64_t)t->count * 3 + 2;
        if (want > INT32_MAX) return 0;
        int32_t prime = next_prime((int32_t)want);
        if (prime < 2) return 0;
        HashEntry *ne = (HashEntry *)calloc_n((uint32_t)prime, sizeof(HashEntry));
        if (!ne) return 0;                    // keep the old table intact on OOM
        HashEntry *e = GP(HashEntry, t->entries);
        t->size = (uint32_t)prime;
        t->count = 0;
        GPSET(t->entries, ne);
        for (uint32_t i = 0; i < old; i++)
            if (e && e[i].key) hash_add(t, GP(const char, e[i].key), e[i].value);
        vc_free(e);
        t->regrows++;
        t->moved += t->count;
    }
    return hash_add(t, key, value);
}

NamedTable *phoneset_new(int32_t n) {
    if (n < 0) return NULL;
    NamedTable *ps = calloc_n(1, sizeof(NamedTable));
    if (!ps) return NULL;
    HashTable *names = hash_new(n);
    GPSET(ps->names, names);
    GPSET(ps->items, (GPTR(void) *)calloc_n((uint32_t)n, sizeof(GPTR(void))));
    GPSET(ps->base, (uint8_t *)calloc_n((uint32_t)n, 1));
    GPSET(ps->left, (uint8_t *)calloc_n((uint32_t)n, 1));
    GPSET(ps->right, (uint8_t *)calloc_n((uint32_t)n, 1));
    GPSET(ps->ctx, (uint8_t *)calloc_n((uint32_t)n, 1));
    GPSET(ps->nparts, (uint8_t *)calloc_n((uint32_t)n, 1));
    GPSET(ps->kind, (int32_t *)calloc_n((uint32_t)n, 4));
    if (!names || (n > 0 && (!ps->items || !ps->base || !ps->left || !ps->right || !ps->ctx || !ps->nparts || !ps->kind))) {
        phoneset_free(ps);
        return NULL;
    }
    return ps;
}

void phoneset_set(NamedTable *ps, const char *name, int32_t idx, int32_t base, int32_t kind, int32_t nparts) {
    char *dup;
    if (!ps || !name || idx < 0 || idx >= ps->count) return;
    dup = str_dup0(name);
    if (!dup) return;
    hash_add_grow(GP(HashTable, ps->names), dup, idx);
    GPSET(GP(GPTR(void), ps->items)[idx], (void *)dup);
    GP(uint8_t, ps->base)[idx] = (uint8_t)base;
    GP(uint8_t, ps->nparts)[idx] = (uint8_t)nparts;
    GP(int32_t, ps->kind)[idx] = kind;
}

int32_t phoneset_kind(const NamedTable *ps, int32_t i) {
    return ps && i >= 0 && i < ps->count ? GP(int32_t, ps->kind)[i] : 0;
}
int32_t phoneset_nparts(const NamedTable *ps, int32_t i) {
    return ps && i >= 0 && i < ps->count ? GP(uint8_t, ps->nparts)[i] : 0;
}

int32_t phone_spec_split(const char *s, char *a, char *b, char *c, char *d) {
    size_t na = 0, nb = 0, nc = 0, nd = 0;
    const size_t ca = 0x80, cb = 0x20, cc = 0x20, cd = 0x20;
    if (a) a[0] = 0;
    if (b) b[0] = 0;
    if (c) c[0] = 0;
    if (d) d[0] = 0;
    while (*s != '(' && *s) { if (a && na + 1u < ca) a[na++] = *s; s++; }
    if (a) a[na] = 0;
    if (!*s) return 1;
    s++;
    while (*s != ',' && *s) { if (b && nb + 1u < cb) b[nb++] = *s; s++; }
    if (b) b[nb] = 0;
    if (!*s) return 2;
    s++;
    while (*s != ')' && *s) { if (c && nc + 1u < cc) c[nc++] = *s; s++; }
    if (c) c[nc] = 0;
    if (!*s) return 3;
    s++;
    while (*s) { if (d && nd + 1u < cd) d[nd++] = *s; s++; }
    if (d) d[nd] = 0;
    return 4;
}

// sscanf(p, "%s%d%d%d%d\n", ...) as the emulator's MSVCRT does it (the file is well formed)
static void scan_phone_line(const char *p, char *tok, int32_t *v[4]) {
    while (vc_isspace((uint8_t)*p)) p++;
    size_t n = 0, skip = 0;
    while (p[skip] && !vc_isspace((uint8_t)p[skip])) {
        if (n < 0x9f) tok[n++] = p[skip];     /* caller's buffer is 0xa0 bytes */
        skip++;
    }
    tok[n] = 0;
    p += skip;
    for (int k = 0; k < 4; k++) {
        while (vc_isspace((uint8_t)*p)) p++;
        char buf[64];
        int m = 0;
        while (m < 63 && ((p[m] >= '0' && p[m] <= '9') || (m == 0 && (p[m] == '-' || p[m] == '+')))) {
            buf[m] = p[m];
            m++;
        }
        buf[m] = 0;
        if (!m) return;
        *v[k] = (int32_t)strtol(buf, NULL, 10);
        p += m;
    }
}

void phoneset_free(NamedTable *ps) {
    if (!ps) return;
    if (ps->items) {
        GPTR(void) *items = GP(GPTR(void), ps->items);
        for (int32_t i = 0; i < ps->count; i++)
            if (items[i]) vc_free(GP(void, items[i]));
        vc_free(GP(void, ps->items));
    }
    if (ps->names) {
        HashTable *h = GP(HashTable, ps->names);
        if (h->entries) vc_free(GP(void, h->entries));
        vc_free(h);
    }
    if (ps->base) vc_free(GP(void, ps->base));
    if (ps->left) vc_free(GP(void, ps->left));
    if (ps->right) vc_free(GP(void, ps->right));
    if (ps->ctx) vc_free(GP(void, ps->ctx));
    if (ps->nparts) vc_free(GP(void, ps->nparts));
    if (ps->kind) vc_free(GP(void, ps->kind));
    vc_free(ps);
}

int32_t phoneset_load(void *stg, const char *name, GPTR(NamedTable) *out) {
    size_t n = strlen(name) + 1;
    uint16_t *w = vc_malloc(2 * n);
    if (!w) return (int32_t)0x8007000eu;
    vc_MultiByteToWideChar_cp1252((const uint8_t *)name, (int)n, w);     // (with its NUL, as -1 converts)
    void *stm;
    int32_t hr = vc_stg_open_stream(stg, w, &stm);
    vc_free(w);
    if (hr < 0) return hr;
    uint32_t size;
    hr = vc_stm_size(stm, &size);
    if (hr < 0) {
        vc_com_release(stm);
        return hr;
    }
    if (size == UINT32_MAX) { vc_com_release(stm); return (int32_t)0x8007000eu; }
    char *buf = vc_malloc(size + 1);
    if (!buf) {
        vc_com_release(stm);
        return (int32_t)0x8007000eu;
    }
    vc_stm_read(stm, buf, size, NULL);
    buf[size] = 0;
    vc_com_release(stm);
    int32_t idx = 0, base = 0, kind = 0, parts = 0, lines = 0;
    for (const char *q = buf; *q; q++)
        if (*q == '\r') lines++;
    NamedTable *ps = phoneset_new(lines);
    if (!ps) { vc_free(buf); return (int32_t)0x8007000eu; }
    ps->count = lines;
    GPSET(*out, ps);
    GPSET(ps->name, name);
    char tok[0xa0];
    for (char *q = buf; *q;) {
        int32_t *v[4] = { &kind, &parts, &base, &idx };
        char *cr = strchr(q, '\r');
        if (!cr) break;
        scan_phone_line(q, tok, v);
        if (kind == 0) ps->nzero++;
        int32_t np = 1;
        if (kind == -2) {
            ps->nsplit++;
            np = parts;
        }
        phoneset_set(ps, tok, idx, base, kind, np);
        q = cr + 1;
        if (*q == '\n') q++;
    }
    vc_free(buf);
    int32_t n2 = idx++;
    for (int32_t k = 0; k < n2; k++) {
        if (phoneset_kind(ps, k) != -2) continue;
        int32_t m = phoneset_nparts(ps, k);
        for (int32_t j = 1; j < m; j++) {
            char nm[0x100];
            sprintf(nm, DLLVAR(const char, 0x6371efe4), GP(const char, named_item(ps, k)), j);    // "%s(%d)"
            phoneset_set(ps, nm, idx, k, j + 1000, 1);
            idx++;
        }
    }
    if (idx > ps->count) idx = ps->count;
    ps->count = idx;
    for (int32_t i = 0; i < ps->count; i++) {
        if (i == GP(uint8_t, ps->base)[i]) {
            GP(uint8_t, ps->left)[i] = 0xff;
            GP(uint8_t, ps->right)[i] = 0xff;
            GP(uint8_t, ps->ctx)[i] = 0;
        } else {
            char a[0x80], b[0x20], c[0x20], d[0x20];
            const char *item = GP(const char, GP(GPTR(void), ps->items)[i]);
            if (!item) {
                GP(uint8_t, ps->left)[i] = 0xff;
                GP(uint8_t, ps->right)[i] = 0xff;
                GP(uint8_t, ps->ctx)[i] = 0;
                continue;
            }
            phone_spec_split(item, a, b, c, d);
            GP(uint8_t, ps->left)[i] = (uint8_t)named_index(ps, b);
            GP(uint8_t, ps->right)[i] = (uint8_t)named_index(ps, c);
            GP(uint8_t, ps->ctx)[i] = (uint8_t)d[0];
        }
    }
    return 0;
}
