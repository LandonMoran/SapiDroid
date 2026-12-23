// Voice loading for the unit stage: the voice file's streams (VcHeader, PhoneFile, TreeImage, Senone,
// AltUnits) into the unit stage's tables.
#include "unitsel.h"
#include "voice.h"
#include "fe_input.h"
#include "crt_vc.h"
#include "vcrt.h"
#include "x87.h"
#include <limits.h>
#include <math.h>
#include <stdint.h>
#include <string.h>

void alt_arg(int32_t flag, const char **pp, uint8_t *count, GPTR(const int16_t) *ptr) {
    if (!flag) {
        *count = 0;
        *ptr = 0;
        return;
    }
    *count = (uint8_t)**pp;
    (*pp)++;
    GPSET(*ptr, (const int16_t *)(const void *)*pp);
    *pp += *count * 2;
}

static void alt_clear_bucket(GPTR(AltBucket) *slot) {
    AltBucket *b = GP(AltBucket, *slot);
    if (!b) return;
    if (b->keys) vc_free(GP(void, b->keys));
    if (b->units) vc_free(GP(void, b->units));
    if (b->tails) vc_free(GP(void, b->tails));
    if (b->flags) vc_free(GP(void, b->flags));
    if (b->nleft) vc_free(GP(void, b->nleft));
    if (b->nright) vc_free(GP(void, b->nright));
    if (b->left) vc_free(GP(void, b->left));
    if (b->right) vc_free(GP(void, b->right));
    if (b->nunits) vc_free(GP(void, b->nunits));
    vc_free(b);
    GPSET(*slot, (AltBucket *)(void *)0);
}

/* Bounded form of alt_arg: consumes one optional count-prefixed int16 array. */
static int alt_arg_bounded(int32_t flag, const uint8_t **pp, const uint8_t *end, uint8_t *count,
                           GPTR(const int16_t) *ptr) {
    GPSET(*ptr, (const int16_t *)(const void *)0);
    *count = 0;
    if (!flag) return 0;
    if (*pp >= end) return -1;
    uint8_t k = **pp;
    (*pp)++;
    if ((size_t)(end - *pp) < (size_t)k * 2u) return -1;
    *count = k;
    GPSET(*ptr, (const int16_t *)(const void *)*pp);
    *pp += (size_t)k * 2u;
    return 0;
}

int32_t alt_parse(const char *buf, size_t size, int32_t n, GPTR(AltBucket) *out) {
    if (!out || n < 0) return -1;
    for (int32_t i = 0; i < n; i++) GPSET(out[i], (AltBucket *)(void *)0);
    if (size > (size_t)INT32_MAX) return -1;
    if (n == 0) return 0;
    if (!buf) return -1;
    const uint8_t *p = (const uint8_t *)buf;
    const uint8_t *end = p + size;
    int32_t off = 0;
    for (int32_t i = 0; i < n; i++) {
        AltBucket *b = vc_calloc(1, sizeof(AltBucket));
        GPSET(out[i], b);
        if (!b) goto fail;
        if ((size_t)(end - p) < 4u) goto fail;
        int32_t cnt;
        memcpy(&cnt, p, sizeof cnt);
        p += 4;
        if (cnt < 0) goto fail;
        /* Every rule needs at least a key NUL, a flag byte, a unit count and a tail NUL. */
        if ((uint64_t)(uint32_t)cnt > (uint64_t)(size_t)(end - p)) goto fail;
        if (off > INT32_MAX - cnt) goto fail;
        b->first_id = off;
        off += cnt;
        b->count = cnt;
        uint32_t c = (uint32_t)cnt;
        if (!c) continue;
        if (sizeof(size_t) < 8 && c > 0x1fffffffu) goto fail;
        GPSET(b->keys, (GPTR(const char) *)vc_malloc((size_t)c * sizeof(GPTR(char))));
        GPSET(b->units, (GPTR(const int16_t) *)vc_malloc((size_t)c * sizeof(GPTR(int16_t))));
        GPSET(b->tails, (GPTR(const char) *)vc_malloc((size_t)c * sizeof(GPTR(char))));
        GPSET(b->flags, (uint8_t *)vc_malloc(c));
        GPSET(b->nleft, (uint8_t *)vc_malloc(c));
        GPSET(b->nright, (uint8_t *)vc_malloc(c));
        GPSET(b->left, (GPTR(const int16_t) *)vc_malloc((size_t)c * sizeof(GPTR(int16_t))));
        GPSET(b->right, (GPTR(const int16_t) *)vc_malloc((size_t)c * sizeof(GPTR(int16_t))));
        GPSET(b->nunits, (int16_t *)vc_malloc((size_t)c * 2u));
        if (!b->keys || !b->units || !b->tails || !b->flags || !b->nleft || !b->nright || !b->left ||
            !b->right || !b->nunits)
            goto fail;
        for (uint32_t j = 0; j < c; j++) {
            const uint8_t *z = memchr(p, 0, (size_t)(end - p));
            if (!z) goto fail;
            GPSET(GP(GPTR(const char), b->keys)[j], (const char *)(const void *)p);
            p = z + 1;
            if (p >= end) goto fail;
            uint8_t f = *p++;
            ((uint8_t *)GP(const uint8_t, b->flags))[j] = f;
            if (alt_arg_bounded(f & 4, &p, end, (uint8_t *)GP(const uint8_t, b->nleft) + j,
                                GP(GPTR(const int16_t), b->left) + j) != 0)
                goto fail;
            if (alt_arg_bounded(f & 8, &p, end, (uint8_t *)GP(const uint8_t, b->nright) + j,
                                GP(GPTR(const int16_t), b->right) + j) != 0)
                goto fail;
            if ((size_t)(end - p) < 2u) goto fail;
            int16_t nu;
            memcpy(&nu, p, sizeof nu);
            p += 2;
            if (nu < 0 || (size_t)nu > (size_t)(end - p) / 2u) goto fail;
            ((int16_t *)GP(const int16_t, b->nunits))[j] = nu;
            GPSET(GP(GPTR(const int16_t), b->units)[j], (const int16_t *)(const void *)p);
            p += (size_t)nu * 2u;
            z = memchr(p, 0, (size_t)(end - p));
            if (!z) goto fail;
            GPSET(GP(GPTR(const char), b->tails)[j], (const char *)(const void *)p);
            p = z + 1;
        }
    }
    return 0;
fail:
    for (int32_t i = 0; i < n; i++) alt_clear_bucket(&out[i]);
    return -1;
}

void alt_units_load(void *stg, const uint16_t *name, int32_t n, GPTR(AltRules) *out) {
    if (out) GPSET(*out, (AltRules *)(void *)0);
    if (!out || !stg || !name || n <= 0) return;
    void *stm = NULL;
    if (vc_stg_open_stream(stg, name, &stm) < 0 || !stm) return;
    uint32_t size = 0;
    if (vc_stm_size(stm, &size) < 0) {
        vc_com_release(stm);
        return;
    }
    char *buf = size ? vc_malloc(size) : NULL;
    if (size && !buf) {
        vc_com_release(stm);
        return;
    }
    uint32_t got = 0;
    if (vc_stm_read(stm, buf, size, &got) < 0 || got != size) {
        vc_free(buf);
        vc_com_release(stm);
        return;
    }
    AltRules *r = vc_calloc((size_t)(uint32_t)n, sizeof(GPTR(AltBucket)));
    if (!r) {
        vc_free(buf);
        vc_com_release(stm);
        return;
    }
    if (alt_parse(buf, size, n, (GPTR(AltBucket) *)(void *)r) != 0) {
        vc_free(r);
        r = NULL;
    }
    vc_free(buf);
    vc_com_release(stm);
    GPSET(*out, r);
}

void unit_voice_scan(UnitStage *u, int32_t voice, int32_t variant) {
    (void)u;
    const ModeTable *mt = GP(const ModeTable, GP(GPTR(const ModeTable), *DLLPTR(GPTR(const ModeTable), 0x63738bc0))[voice]);
    if (!mt || !mt->modes || variant <= 0 || variant > mt->count) return;
    const uint8_t *d = GP(const uint8_t, GP(GPTR(const uint8_t), mt->modes)[variant]);
    if (!d) return;
    uint32_t n = voice_rec_count(d);
    for (uint32_t i = 0; i < n; i++) {
        int32_t key, len;
        voice_rec(d, i, &key, &len);
    }
}

int32_t unit_init(UnitStage *u, uint8_t *qin, uint8_t *qout, void *stg, const uint8_t *voice, int32_t voice_idx,
                  int32_t variant, uint32_t hwnd, uint32_t msg) {
    if (!u || !stg || !voice) return -1;
    GPSET(u->in, (struct Queue *)(void *)qin);
    GPSET(u->out, (struct Queue *)(void *)qout);
    uint32_t rate = *(const uint16_t *)(const void *)(voice + 0x8d6);
    u->rate = rate;
    u->default_rate = rate;
    u->fast_rate = (uint32_t)x87_ftol((double)rate * (double)0.6666666865348816f);
    unit_rate_update(u);
    u->notify_hwnd = hwnd;
    u->notify_msg = msg;
    void *stm = NULL;
    int32_t hr = vc_stg_open_stream(stg, DLLVAR(const uint16_t, 0x6371ef30), &stm);      // L"VcHeader"
    if (hr < 0 || !stm) return -1;
    u->amp = 0xffff;
    uint8_t *hdr = vc_malloc(0x8f8);
    if (!hdr) {
        vc_com_release(stm);
        return -1;
    }
    uint32_t got = 0;
    hr = vc_stm_read(stm, hdr, 0x8f8, &got);
    u->tree_mode = 1;
    if (hr < 0 || got != 0x8f8) {
        vc_free(hdr);
        vc_com_release(stm);
        return -1;
    }
    if (memcmp(hdr, DLLVAR(const uint8_t, 0x6369f168), 16) == 0) u->tree_mode = 2;
    vc_free(hdr);
    vc_com_release(stm);
    stm = NULL;
    GPTR(const NamedTable) *pn = &u->phone_names;
    hr = phoneset_load(stg, DLLVAR(const char, 0x63721b9c), (GPTR(NamedTable) *)pn);     // "PhoneFile"
    const NamedTable *ps = GP(const NamedTable, u->phone_names);
    if (hr < 0 || !ps || ps->nzero <= 0 || ps->nzero > 150) return -1;
    u->senone_base = ps->nzero;
    u->sil_phone = named_index(ps, DLLVAR(const char, 0x6371c010));      // "SIL"
    if (u->sil_phone < 0 || u->sil_phone >= ps->count) return -1;
    GPTR(SenoneTree) *pt = (GPTR(SenoneTree) *)&u->tree;
    if (u->tree_mode == 1) hr = senone_tree_load(stg, DLLVAR(const char, 0x63721b90), ps, pt);    // "TreeImage"
    else hr = senone_tree_load_old(stg, DLLVAR(const char, 0x63721b90), ps, pt);
    const SenoneTree *tree = GP(const SenoneTree, u->tree);
    if (hr < 0 || !tree || !tree->phone_units || tree->nmodels < u->senone_base) return -1;
    const uint32_t *units = (const uint32_t *)(const void *)GP(const uint16_t, tree->phone_units);
    for (int32_t i = 0; i < u->senone_base; i++) {
        if (units[i + 1] < units[i] || units[i + 1] - units[i] > 0xffffu) return -1;
        int32_t c = (int32_t)(units[i + 1] - units[i]);
        if (c > 0) {
            u->stats[i] = (SenStat *)vc_malloc((size_t)(uint32_t)c << 4);
            if (!u->stats[i]) return -1;
        } else u->stats[i] = 0;
    }
    hr = vc_stg_open_stream(stg, DLLVAR(const uint16_t, 0x63721b80), &stm);     // L"Senone"
    if (hr < 0 || !stm) return -1;
    int32_t nrec = 0;
    hr = vc_stm_read(stm, &nrec, 4, &got);
    if (hr < 0 || got != 4 || nrec < 0 || nrec > 0x100000) {
        vc_com_release(stm);
        return -1;
    }
    for (int32_t k = 0; k < nrec; k++) {
        SenoneRec r;
        hr = vc_stm_read(stm, &r, 0x1c, &got);
        if (hr < 0 || got != 0x1c) {
            vc_com_release(stm);
            return -1;
        }
        char nm[9];
        memcpy(nm, r.name, 8);
        nm[8] = 0;
        int32_t p = named_index(ps, nm);
        if (p < 0 || p >= u->senone_base || p >= 150) {
            vc_com_release(stm);
            return -1;
        }
        SenStat *base = (SenStat *)(uintptr_t)GP(const SenStat, u->stats[p]);
        int32_t c = (int32_t)(units[p + 1] - units[p]);
        if (!base || c < 0 || r.idx < 1 || r.idx > c) {
            vc_com_release(stm);
            return -1;
        }
        SenStat *st = base + (r.idx - 1);
        st->_8 = r.c;
        memcpy(&st->scale, &r.a, 4);
        memcpy(&st->_4, &r.b, 4);
        st->var = (float)exp((double)st->_8 - (double)r.d);
    }
    vc_com_release(stm);
    GPTR(AltRules) *pl = (GPTR(AltRules) *)&u->lattice;
    alt_units_load(stg, DLLVAR(const uint16_t, 0x63721b6c), u->senone_base, pl);     // L"AltUnits"
    if (variant < 0) unit_voice_scan(u, voice_idx, -variant);
    return 1;
}

void unit_free(UnitStage *u) {
    if (!u) return;
    if (u->lattice) {
        AltRules *r = GP(AltRules, u->lattice);
        int n = u->senone_base;
        if (n < 0) n = 0;
        if (n > 256) n = 256;
        for (int i = 0; i < n; i++) alt_clear_bucket((GPTR(AltBucket) *)(void *)&r->bucket[i]);
        vc_free(r);
    }
    if (u->tree) {
        SenoneTree *t = GP(SenoneTree, u->tree);
        senone_tree_free(t);
        GPSET(u->tree, (SenoneTree *)(void *)0);
    }
    if (u->phone_names) {
        NamedTable *ps = GP(NamedTable, u->phone_names);
        phoneset_free(ps);
        GPSET(u->phone_names, (NamedTable *)(void *)0);
    }
    for (int i = 0; i < 150; i++) {
        if (u->stats[i]) vc_free(GP(void, u->stats[i]));
        u->stats[i] = 0;
    }
    if (u->recs) vc_free(GP(void, u->recs));
    if (u->ids) vc_free(GP(void, u->ids));
    if (u->senones) vc_free(GP(void, u->senones));
    vc_event_close(u->ev_stop);
    vc_event_close(u->ev_done);
    vc_free(u);
}

UnitStage *unit_ctor(UnitStage *u) {
    u->out = 0;
    u->in = 0;
    u->_000 = 0;
    u->lattice = 0;
    u->phone_names = 0;
    u->tree = 0;
    u->rate_mode = 0;
    memset(u->cs, 0, sizeof u->cs);
    memset(u->stats, 0, sizeof u->stats);
    vc_InitializeCriticalSection(u->cs);
    u->ev_stop = vc_CreateEventA(1, 0);
    u->ev_done = vc_CreateEventA(1, 0);
    u->cap = 10;
    GPSET(u->recs, (UnitRec *)vc_malloc(0x2f8));
    GPSET(u->ids, (int16_t *)vc_malloc((size_t)(uint32_t)u->cap * 2));
    GPSET(u->senones, (int16_t *)vc_malloc((size_t)(uint32_t)u->cap * 2));
    return u;
}
