#include "senone.h"
#include "vcrt.h"
#include <stddef.h>
#include <string.h>

LAYOUT(SenoneTree, qlists, 0x60);
LAYOUT(SenoneTree, roots, 0x4c);
LAYOUT(PhoneSet, nzero, 0x28);
LAYOUT(SenoneHeader, qs, 0x2c);
LAYOUT(SenoneTree, nodes, 0x5c);
LAYOUT(SenoneHeader, bit_offset, 0x20);

static int is_sil(const char *name) { return name && (name[0] == '+' || vc_strnicmp(name, "SIL", 3) == 0); }

int senone_lookup(const SenoneTree *t, int cur, int left, int right, int pos, int state) {
    if (!t || !t->phones) return -2;
    const PhoneSet *ps = GP(const PhoneSet, t->phones);
    int n = ps->nzero;
    if (n <= 0 || n > 128 || !ps->items) return -2;
    if (cur < 0 || cur >= n || left < 0 || left >= n || right < 0 || right >= n) return -2;
    const int8_t *model = GP(const int8_t, t->model);
    const int8_t *nstates = GP(const int8_t, t->nstates);
    if (!model || !nstates) return -2;
    int m = model[cur];
    if (m < 0 || m >= t->nmodels || m >= 128) return -2;
    if (state < 0 || state >= nstates[m]) return -2;
    GPTR(const TreeRoot) *roots = GP(GPTR(const TreeRoot), t->roots);
    if (!roots || !roots[m]) return -2;
    const TreeRoot *root = GP(const TreeRoot, roots[m]) + state;
    if (root->present == 0) return -1;
    if (!root->nodes) return -2;
    uint32_t p;
    switch (pos) {
    case 'b': case 'B': p = 1; break;
    case 'e': case 'E': p = 2; break;
    case 's': case 'S': p = 4; break;
    case 0: p = 8; break;
    default: return -2;
    }
    if (t->ignore_position) p = 8;
    GPTR(const char) *names = (GPTR(const char) *)GP(GPTR(void), ps->items);
    if (!names || !names[left] || !names[right]) return -2;
    if (is_sil(GP(const char, names[left]))) left = t->sil;
    const char *rn = GP(const char, names[right]);
    if (is_sil(rn)) right = t->sil;
    else if (t->word_end_right >= 0 && (p == 2 || p == 4)) right = t->word_end_right;
    const SenoneHeader *h = GP(const SenoneHeader, t->hdr);
    if (!h) return -2;
    int off = h->bit_offset, base = h->right_base;
    int stride = t->qstride;
    if (off < 0 || base < 0 || stride <= 0) return -2;
    int L = left + off + 4, R = right + off + 4;
    int lw = L / 32;
    uint32_t lbit = 1u << (L % 32);
    uint32_t rbit = 1u << (R % 32);
    int rw = R / 32 + base;
    if (lw < 0 || lw >= stride || rw < 0 || rw >= stride) return -2;
    const uint32_t *qbits = GP(const uint32_t, t->qbits);
    const uint16_t *qlists = GP(const uint16_t, t->qlists);
    if (!qbits || !qlists) return -2;
    const TreeNode *nodes = GP(const TreeNode, root->nodes), *node = nodes;
    if (off) p |= 1u << (state + 4);
    if (t->flags & 2) {
        int C = cur + off + 4;
        uint32_t cbit = 1u << (C % 32);
        int cw = C / 32 + base * 2;
        if (cw < 0 || cw >= stride) return -2;
        for (int steps = 0; steps < 4096; steps++) {
            if (node->yes < 0) return node->no;
            int next = node->no;
            const uint16_t *q = qlists + node->qlist;
            for (int guard = 0; *q != 0xffff && guard < 0x100000; q++, guard++) {
                uint32_t qi = *q;
                if (qi >= (uint32_t)t->nrows) return -2;
                const uint32_t *row = qbits + (size_t)stride * qi;
                if ((p & row[0]) == p && (row[lw] & lbit) && (row[rw] & rbit) && (row[cw] & cbit)) {
                    next = node->yes;
                    break;
                }
            }
            if (next < 0) return -2;
            node = nodes + next;
        }
        return -2;
    }
    for (int steps = 0; steps < 4096; steps++) {
        if (node->yes < 0) return node->no;
        int next = node->no;
        const uint16_t *q = qlists + node->qlist;
        for (int guard = 0; *q != 0xffff && guard < 0x100000; q++, guard++) {
            uint32_t qi = *q;
            if (qi >= (uint32_t)t->nrows) return -2;
            const uint32_t *row = qbits + (size_t)stride * qi;
            if ((p & row[0]) == p && (row[lw] & lbit) && (row[rw] & rbit)) {
                next = node->yes;
                break;
            }
        }
        if (next < 0) return -2;
        node = nodes + next;
    }
    return -2;
}

void phone_fixups(char *ph, int n) {
    static const char *const from[5] = { "DX", "AW0", "AY0", "EY0", "OY0" };
    static const char *const to[5] = { "T", "AW1", "AY1", "EY1", "OY1" };
    if (!ph) return;
    for (; n > 0; n--, ph += 100) {
        for (int k = 0; k < 5; k++) {
            if (vc_strcmp(ph, from[k]) == 0) {
                strcpy(ph, to[k]);
                break;
            }
        }
    }
}

// ------------------------------------------------------------------ loading (the TreeImage stream)

#include "crt_vc.h"
#include <stdlib.h>

static int rd_bytes(void *stm, void *dst, uint32_t n) {
    uint32_t got = 0;
    if (!stm || (!dst && n)) return -1;
    if (vc_stm_read(stm, dst, n, &got) < 0 || got != n) return -1;
    return 0;
}
static int rd32be(void *stm, void *dst) {
    uint8_t b[4];
    if (rd_bytes(stm, b, 4) != 0) return -1;
    uint32_t v = (uint32_t)b[0] << 24 | (uint32_t)b[1] << 16 | (uint32_t)b[2] << 8 | (uint32_t)b[3];
    memcpy(dst, &v, 4);
    return 0;
}
static int rd16be(void *stm, uint16_t *dst) {
    uint8_t b[2];
    if (rd_bytes(stm, b, 2) != 0) return -1;
    *dst = (uint16_t)((uint16_t)b[0] << 8 | (uint16_t)b[1]);
    return 0;
}
// one NUL-terminated string, a byte at a time: its length with the NUL, or -1 if the stream ended
static int32_t rd_str(void *stm, char *dst, size_t cap) {
    uint32_t got;
    size_t n = 0;
    if (!stm || !dst || cap == 0) return -1;
    for (;;) {
        uint8_t c;
        if (vc_stm_read(stm, &c, 1, &got) < 0 || got != 1) return -1;
        if (n + 1 >= cap) return -1;
        dst[n++] = (char)c;
        if (!c) return (int32_t)n;
    }
}

// the header block holds pointers; a portable build's are wider than the file's layout assumes
#ifdef DECOMP_HOOK
#define HDR_EXTRA(count) 0
#else
#define HDR_EXTRA(count) ((size_t)(count) * (sizeof(SenoneQ) - 8) + offsetof(SenoneHeader, qs) - 0x2c)
#endif

int32_t senone_header_load(void *stm, SenoneTree *t, GPTR(SenoneHeader) *out) {
    if (out) GPSET(*out, (SenoneHeader *)(void *)0);
    if (!stm || !t || !out) return (int32_t)0x80004005u;
    int32_t v;
    if (rd32be(stm, &v) != 0) return (int32_t)0x80004005u;
    if (v == 0) {
        GPSET(*out, (SenoneHeader *)(void *)0);
        return 0;
    }
    if (v < 0) {
        t->flags = (uint32_t)(-(int64_t)v);
        if (rd32be(stm, &v) != 0) return (int32_t)0x80004005u;
    } else t->flags = 0;
    int64_t v64 = (int64_t)v + 8;
    if (v64 < 0 || v64 > (1 << 26)) return (int32_t)0x80004005u;
    uint32_t right_base = 0;
    if (rd32be(stm, &right_base) != 0) return (int32_t)0x80004005u;
    char name[0x100];
    int32_t len = rd_str(stm, name, sizeof name);
    if (len < 0) return (int32_t)0x80004005u;
    int32_t count = 0;
    if (rd32be(stm, &count) != 0) return (int32_t)0x80004005u;
    uint32_t v08[5];
    for (int k = 0; k < 5; k++)
        if (rd32be(stm, &v08[k]) != 0) return (int32_t)0x80004005u;
    if (right_base == 0 || right_base > 0x10000u || count < 0 || count > 4096) return (int32_t)0x80004005u;
    size_t rows_bytes = (size_t)(uint32_t)count * (size_t)right_base * 4u;
    if (rows_bytes > 0x7fffffffu) return (int32_t)0x80004005u;
    size_t need = offsetof(SenoneHeader, qs) + (size_t)(uint32_t)count * sizeof(SenoneQ) + rows_bytes +
                  ((size_t)(uint32_t)count + 2u) * 0x100u + (size_t)(uint32_t)count * 4u + 64u;
    if (need > 0x7fffffffu) return (int32_t)0x80004005u;
    SenoneHeader *h = calloc_n((uint32_t)need, 1);
    if (!h) return (int32_t)0x8007000eu;
    GPSET(*out, h);
    h->right_base = (int32_t)right_base;
    h->count = count;
    for (int k = 0; k < 5; k++) h->v08[k] = (int32_t)(v08[k] + 400u);
    GPSET(h->q, h->qs);
    uint8_t *p = (uint8_t *)&h->qs[count];
    for (int32_t i = 0; i < h->count; i++) {
        GPSET(h->qs[i].row, (uint32_t *)(void *)p);
        p += (size_t)right_base * 4u;
    }
    GPSET(h->name, (char *)p);
#ifdef DECOMP_HOOK
    h->state_q = (uint32_t)v;       // (the block's size, overwritten before anyone reads it)
#endif
    memcpy(p, name, (size_t)len);
    p += (size_t)len;
    int32_t nstate = 0;
    for (int32_t i = 0; i < h->count; i++) {
        int32_t l = rd_str(stm, (char *)p, 0x100);
        if (l < 0) {
            GPSET(*out, (SenoneHeader *)(void *)0);
            vc_free(h);
            return (int32_t)0x80004005u;
        }
        if (vc_strnicmp((char *)p, DLLVAR(const char, 0x6371c018), 7) == 0) nstate++;     // "STATEID"
        GPSET(h->qs[i].name, (char *)p);
        p += (size_t)l;
        uint32_t *row = GP(uint32_t, h->qs[i].row);
        for (uint32_t k = 0; k < right_base; k++)
            if (rd32be(stm, &row[k]) != 0) {
                GPSET(*out, (SenoneHeader *)(void *)0);
                vc_free(h);
                return (int32_t)0x80004005u;
            }
    }
    h->bit_offset = nstate;
    return 0;
}

#ifdef DECOMP_HOOK
#define TREE_PTR_EXTRA(n) 0
#else
#define TREE_PTR_EXTRA(n) ((size_t)(n) * (sizeof(GPTR(char)) - 4))
#endif

int32_t senone_tree_load(void *stg, const char *name, const PhoneSet *ps, GPTR(SenoneTree) *out) {
    if (out) GPSET(*out, (SenoneTree *)(void *)0);
    if (!stg || !name || !ps || !out) return (int32_t)0x80004005u;
    size_t n = strlen(name) + 1;
    uint16_t *w = vc_malloc(2 * n);
    if (!w) return (int32_t)0x8007000eu;
    vc_MultiByteToWideChar_cp1252((const uint8_t *)name, (int)n, w);
    void *stm = NULL;
    int32_t hr = vc_stg_open_stream(stg, w, &stm);
    vc_free(w);
    if (hr < 0 || !stm) return hr < 0 ? hr : (int32_t)0x80004005u;
    if (ps->nzero <= 0 || ps->nzero > 128 || !ps->items) {
        vc_com_release(stm);
        return (int32_t)0x80004005u;
    }
    SenoneTree *t = calloc_n(1, sizeof(SenoneTree));
    GPSET(*out, t);
    if (!t) {
        vc_com_release(stm);
        return (int32_t)0x8007000eu;
    }
    GPSET(t->phones, ps);
    GPTR(SenoneHeader) hdr = 0;
    hr = senone_header_load(stm, t, &hdr);
    t->hdr = hdr;
    if (hr < 0) {
        vc_com_release(stm);
        GPSET(*out, (SenoneTree *)(void *)0);
        return hr;
    }
    char names[0x100][0x100];     // (the original's 64 KB frame)
    size_t total = 0;
    if (t->flags & 2) {
        int32_t nmodels = 0;
        if (rd32be(stm, &nmodels) != 0 || nmodels <= 0 || nmodels > 128) goto bad;
        t->nmodels = nmodels;
        for (int32_t i = 0; i < t->nmodels; i++) {
            int32_t k = rd_str(stm, names[i], sizeof names[i]);
            if (k < 0) goto bad;
            total += (size_t)k;
        }
    } else {
        t->nmodels = ps->nzero;
        if (t->nmodels <= 0 || t->nmodels > 128) goto bad;
        GPTR(void) *items = GP(GPTR(void), ps->items);
        if (!items) goto bad;
        for (int32_t i = 0; i < ps->nzero; i++) {
            const char *nm = GP(const char, items[i]);
            if (!nm) goto bad;
            size_t len = strlen(nm);
            if (len >= sizeof names[i]) goto bad;
            memcpy(names[i], nm, len + 1);
            total += len + 1;
        }
    }
    int32_t m = t->nmodels;
    if (m <= 0 || m > 128 || ps->nzero > m) goto bad;
    size_t extra = TREE_PTR_EXTRA((size_t)m);
    if (total > 0x100000u || (size_t)ps->nzero > 0x100000u || (size_t)m > 0x100000u) goto bad;
    size_t blk_size = total + (size_t)ps->nzero + (size_t)m * 10u + 4u + extra;
    if (blk_size > UINT32_MAX) goto bad;
    uint8_t *blk = calloc_n((uint32_t)blk_size, 1);
    GPSET(t->phone_units, (uint16_t *)(void *)blk);
    if (!blk) goto bad;
    GPTR(char) *mnames = (GPTR(char) *)(void *)(blk + 4 * m + 4);
    GPSET(t->model_names, mnames);
    int8_t *nst = (int8_t *)(mnames + m);
    GPSET(t->nstates, nst);
    GPSET(t->tree_states, nst + m);
    int8_t *model = nst + 2 * m;
    GPSET(t->model, model);
    char *sp = (char *)(model + ps->nzero);
    size_t used_strings = 0;
    for (int32_t i = 0; i < m; i++) {
        size_t len = strlen(names[i]);
        GPSET(mnames[i], sp);
        memcpy(sp, names[i], len + 1);
        sp += len + 1;
        used_strings += len + 1;
    }
    if (used_strings != total) goto bad;
    if (t->flags & 2) {
        if (rd_bytes(stm, model, (uint32_t)ps->nzero) != 0) goto bad;
        for (int32_t i = 0; i < ps->nzero; i++)
            if (model[i] < 0 || model[i] >= m) goto bad;
    } else {
        for (int32_t i = 0; i < ps->nzero; i++) model[i] = (int8_t)i;
    }
    SenoneHeader *h = GP(SenoneHeader, t->hdr);
    if (h) {
        int64_t qs = (int64_t)h->right_base * 2;
        if (t->flags & 2) qs += h->right_base;
        if (t->flags & 1) qs += (int64_t)h->right_base * 2;
        if (qs <= 0 || qs > 0x100000) goto bad;
        t->qstride = (int32_t)qs;
        char a[0x100], b[0x60];
        int32_t la = rd_str(stm, a, sizeof a);
        int32_t lb = la < 0 ? -1 : rd_str(stm, b, sizeof b);
        if (la < 0 || lb < 0) goto bad;
        char *s = calloc_n((uint32_t)(la + lb), 1);
        GPSET(t->str_a, s);
        if (!s) goto bad;
        memcpy(s, a, (size_t)la);
        GPSET(t->str_b, s + strlen(a) + 1);
        memcpy(GP(char, t->str_b), b, (size_t)lb);
    }
    int32_t chk = 0;
    if (rd32be(stm, &chk) != 0 || chk != ps->nzero) goto bad;
    if (rd_bytes(stm, nst, (uint32_t)m) != 0) goto bad;
    for (int32_t i = 0; i < m; i++) {
        if (nst[i] < 0 || nst[i] > 5) goto bad;
        t->total_states += nst[i];
    }
    if (!h) GPSET(t->tree_states, (int8_t *)GP(const int8_t, t->nstates));
    else {
        uint32_t *units = (uint32_t *)(void *)blk;
        for (int32_t i = 0; i < m + 1; i++) {
            if (rd32be(stm, &units[i]) != 0 || units[i] > 0xffffu) goto bad;
            if (i && units[i] < units[i - 1]) goto bad;
        }
        int8_t *ts = GP(int8_t, t->tree_states);
        if (h->bit_offset == 0) {
            h->state_q = 0;
            for (int32_t i = 0; i < m; i++) ts[i] = nst[i];
        } else {
            // STATEID questions: the name strings move up to make room for an int per state
            SenoneQ *q = GP(SenoneQ, h->q);
            if (!q) goto bad;
            h->bit_offset = 0;
            for (int32_t i = 0; i < m; i++)
                if (nst[i] > h->bit_offset) h->bit_offset = nst[i];
            if (h->bit_offset < 0 || h->bit_offset > 5) goto bad;
            GPSET(h->state_q, (int32_t *)(void *)GP(char, h->name));
            int32_t shift = h->bit_offset * 4;
            for (int32_t k = h->count - 1; k >= 0; k--) {
                char *nm = GP(char, q[k].name);
                if (!nm) goto bad;
                for (int32_t c = (int32_t)strlen(nm); c >= 0; c--) nm[c + shift] = nm[c];
                GPSET(q[k].name, nm + shift);
            }
            char *hn = GP(char, h->name);
            if (!hn) goto bad;
            for (int32_t c = (int32_t)strlen(hn); c >= 0; c--) hn[c + shift] = hn[c];
            GPSET(h->name, hn + shift);
            int32_t *sq = GP(int32_t, h->state_q);
            if (!sq) goto bad;
            for (int32_t i = 0; i < h->bit_offset; i++) sq[i] = -1;
            for (int32_t k = 0; k < h->count; k++) {
                const char *nm = GP(const char, q[k].name);
                if (!nm) goto bad;
                if (vc_strnicmp(nm, DLLVAR(const char, 0x6371c018), 7) == 0) {
                    int32_t id = vc_atoi(nm + 7);
                    if (id < 0 || id >= h->bit_offset) goto bad;
                    sq[id] = k + 400;
                }
            }
            for (int32_t i = 0; i < m; i++) ts[i] = 1;
        }
    }
    if (rd32be(stm, &t->max_senone) != 0 || t->max_senone < 0 || t->max_senone > 0x7fff) goto bad;
    if (rd32be(stm, &t->f0c) != 0) goto bad;
    if (rd32be(stm, &t->ignore_position) != 0) goto bad;
    if (rd32be(stm, &t->sil) != 0 || t->sil < 0 || t->sil >= ps->nzero) goto bad;
    if (rd32be(stm, &t->word_end_right) != 0 || t->word_end_right < -1 || t->word_end_right >= ps->nzero) goto bad;
    if (named_index(ps, DLLVAR(const char, 0x6371c010)) != t->sil) goto bad;     // "SIL"
    if (named_index(ps, DLLVAR(const char, 0x6371c07c)) != t->word_end_right) goto bad;    // "#"
    {
        int64_t sum = 0;
        for (int32_t i = 0; i < m; i++) sum += nst[i];
        if (sum < 0 || sum > 0x100000) goto bad;
        size_t rb_size = (size_t)m * sizeof(GPTR(TreeRoot)) + (size_t)sum * sizeof(TreeRoot);
        if (rb_size > UINT32_MAX) goto bad;
        uint8_t *rb = sum > 0 ? calloc_n((uint32_t)rb_size, 1) : NULL;
        GPTR(const TreeRoot) *roots = (GPTR(const TreeRoot) *)(void *)rb;
        GPSET(t->roots, roots);
        if (sum > 0 && !rb) goto bad;
        TreeRoot *r = (TreeRoot *)(void *)(rb + (size_t)m * sizeof(GPTR(TreeRoot)));
        for (int32_t i = 0; i < m; i++) {
            GPSET(roots[i], r);
            r += nst[i];
        }
    }
    if (h) {
        int32_t nrows = 0;
        if (rd32be(stm, &t->nrows) != 0) goto bad;
        nrows = t->nrows;
        if (nrows <= 0 || nrows > 0x100000 || (uint64_t)(uint32_t)nrows * (uint64_t)t->qstride > 0x1000000ull) goto bad;
        size_t qcount = (size_t)(uint32_t)nrows * (size_t)t->qstride;
        uint32_t *qb = calloc_n((uint32_t)qcount, 4);
        GPSET(t->qbits, qb);
        if (!qb) goto bad;
        for (size_t i = 0; i < qcount; i++)
            if (rd32be(stm, &qb[i]) != 0) goto bad;
        int32_t nnodes = 0, nq = 0;
        if (rd32be(stm, &nnodes) != 0 || nnodes < 0 || nnodes > 0x100000) goto bad;
        if (rd32be(stm, &nq) != 0 || nq < 0 || nq > 0x10000) goto bad;
        TreeNode *nodes = nnodes > 0 ? calloc_n((uint32_t)nnodes, 8) : NULL;
        GPSET(t->nodes, nodes);
        if (nnodes > 0 && !nodes) goto bad;
        uint16_t *ql = nq > 0 ? calloc_n((uint32_t)nq, 2) : NULL;
        uint16_t *qc = ql;
        GPSET(t->qlists, ql);
        if (nq > 0 && !ql) goto bad;
        int8_t *ts = GP(int8_t, t->tree_states);
        if (!ts || (m > 0 && !GP(GPTR(const TreeRoot), t->roots))) goto bad;
        int32_t nodes_left = nnodes;
        TreeNode *np = nodes;
        for (int32_t i = 0; i < m; i++)
            for (int32_t j = 0; j < ts[i]; j++) {
                TreeRoot *root = GP(TreeRoot, GP(GPTR(const TreeRoot), t->roots)[i]) + j;
                if (rd16be(stm, &root->present) != 0 || rd16be(stm, &root->_2) != 0) goto bad;
                if (root->present == 0) continue;
                int32_t cnt = (int32_t)(int16_t)root->present;
                if (cnt <= 0 || cnt > nodes_left) goto bad;
                GPSET(root->nodes, np);
                TreeNode *root_nodes = np;
                for (int32_t k = 0; k < cnt; k++, np++) {
                    nodes_left--;
                    np->qlist = 0;
                    if (rd16be(stm, (uint16_t *)&np->yes) != 0 || rd16be(stm, (uint16_t *)&np->no) != 0 ||
                        rd16be(stm, (uint16_t *)&np->_6) != 0)
                        goto bad;
                    if (np->yes < 0) continue;
                    if (nq <= 0 || qc >= ql + nq || (size_t)(qc - ql) > 0xffffu) goto bad;
                    np->qlist = (uint16_t)(qc - ql);
                    uint16_t c;
                    do {
                        if (qc >= ql + nq) goto bad;
                        if (rd16be(stm, qc) != 0) goto bad;
                        c = *qc++;
                        if (c != 0xffff && c >= (uint32_t)nrows) goto bad;
                    } while (c != 0xffff);
                }
                for (int32_t k = 0; k < cnt; k++) {
                    TreeNode *nd = root_nodes + k;
                    if (nd->yes >= 0 && (nd->yes >= cnt || nd->no < 0 || nd->no >= cnt)) goto bad;
                }
            }
    }
    vc_com_release(stm);
    stm = NULL;
    if (h && h->bit_offset) {
        const int8_t *nstates = GP(const int8_t, t->nstates);
        for (int32_t i = 0; i < m; i++)
            for (int32_t j = 1; j < nstates[i]; j++) {
                TreeRoot *r0 = GP(TreeRoot, GP(GPTR(const TreeRoot), t->roots)[i]);
                r0[j] = r0[0];
            }
    }
    return 0;
bad:
    if (stm) vc_com_release(stm);
    GPSET(*out, (SenoneTree *)(void *)0);
    senone_tree_free(t);
    return (int32_t)0x80004005u;
}

void senone_tree_free(SenoneTree *t) {
    if (!t) return;
    if (t->hdr) vc_free(GP(void, t->hdr));
    if (t->phone_units) vc_free(GP(void, t->phone_units));
    if (t->str_a) vc_free(GP(void, t->str_a));
    if (t->roots) vc_free(GP(void, t->roots));
    if (t->qbits) vc_free(GP(void, t->qbits));
    if (t->nodes) vc_free(GP(void, t->nodes));
    if (t->qlists) vc_free(GP(void, t->qlists));
    vc_free(t);
}
