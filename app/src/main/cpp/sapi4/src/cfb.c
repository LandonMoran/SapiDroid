// Compound file reader (see cfb.h), moved out of the emulator so that the portable build uses the same.
#include "cfb.h"
#include <fcntl.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>

#define ENDOFCHAIN 0xFFFFFFFAu
static uint32_t le32(const uint8_t *p) { return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24); }
static uint16_t le16(const uint8_t *p) { return (uint16_t)(p[0] | (p[1] << 8)); }

static int cfb_range(size_t off, size_t len, size_t size) { return off <= size && len <= size - off; }

static const uint8_t *cfb_sector(Cfb *f, uint32_t s) {
    size_t off;
    if (!f || s >= ENDOFCHAIN || s > (UINT32_MAX / f->ssz)) return NULL;
    off = ((size_t)s + 1u) * (size_t)f->ssz;
    if (!cfb_range(off, f->ssz, f->len)) return NULL;
    return f->data + off;
}

// read a regular-FAT chain into a new buffer
static uint8_t *cfb_read_chain(Cfb *f, uint32_t s, size_t size, size_t *outlen) {
    size_t cap, n = 0;
    uint8_t *buf;
    uint32_t guard = 0;
    if (outlen) *outlen = 0;
    if (!f || !f->ssz || !f->fat || !outlen) return NULL;
    if (size > f->len) return NULL;
    if (size > SIZE_MAX - f->ssz) return NULL;
    cap = size + f->ssz;
    if (cap < 128) cap = 128;
    buf = malloc(cap);
    if (!buf) return NULL;
    while (s < ENDOFCHAIN && guard++ < 10000000) {
        const uint8_t *sec;
        if (s >= f->nfat) break;
        sec = cfb_sector(f, s);
        if (!sec) break;
        if (n + f->ssz > cap) {
            size_t nc = cap;
            uint8_t *nb;
            while (nc < n + f->ssz) {
                if (nc > SIZE_MAX / 2) { nc = n + f->ssz; break; }
                nc *= 2;
            }
            nb = realloc(buf, nc);
            if (!nb) { free(buf); return NULL; }
            buf = nb;
            cap = nc;
        }
        memcpy(buf + n, sec, f->ssz);
        n += f->ssz;
        s = f->fat[s];
    }
    if (size && n > size) n = size;
    *outlen = n;
    return buf;
}

static Cfb *cfb_parse(Cfb *f);

Cfb *cfb_open(const char *path) {
    int fd;
    struct stat st;
    void *map;
    Cfb *f;
    if (!path) return NULL;
    fd = open(path, O_RDONLY);
    if (fd < 0) return NULL;
    if (fstat(fd, &st) != 0 || st.st_size < 512 || st.st_size > (off_t)PTRDIFF_MAX) { close(fd); return NULL; }
    map = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    if (map == MAP_FAILED) return NULL;
    f = calloc(1, sizeof *f);
    if (!f) { munmap(map, (size_t)st.st_size); return NULL; }
    f->data = map;
    f->len = (size_t)st.st_size;
    f->mapped = 1;
    return cfb_parse(f);
}

Cfb *cfb_open_mem(const uint8_t *data, size_t len) {
    Cfb *f;
    if (!data || len < 512) return NULL;
    f = calloc(1, sizeof *f);
    if (!f) return NULL;
    f->data = data;
    f->len = len;
    return cfb_parse(f);
}

static void cfb_parts_free(Cfb *f) {
    free(f->fat); f->fat = NULL;
    free(f->mfat); f->mfat = NULL;
    free(f->ents); f->ents = NULL;
    free(f->ministream); f->ministream = NULL;
}

static Cfb *cfb_parse(Cfb *f) {
    static const uint8_t sig[8] = { 0xD0, 0xCF, 0x11, 0xE0, 0xA1, 0xB1, 0x1A, 0xE1 };
    uint32_t nfatsec, dir0, mfat0, difat0, ndifat;
    uint32_t *difat = NULL, nd = 0;
    uint16_t sshift, mshift;
    size_t dlen = 0, mlen = 0;
    uint8_t *dir = NULL, *mf = NULL;
    if (!f || f->len < 512 || memcmp(f->data, sig, 8)) goto bad;
    sshift = le16(f->data + 30);
    mshift = le16(f->data + 32);
    if (sshift < 7 || sshift > 20 || mshift < 4 || mshift > 20) goto bad;
    f->ssz = 1u << sshift;
    f->mssz = 1u << mshift;
    if (f->ssz > f->len || f->mssz > f->ssz) goto bad;
    nfatsec = le32(f->data + 44);
    dir0 = le32(f->data + 48);
    f->cutoff = le32(f->data + 56);
    mfat0 = le32(f->data + 60);
    difat0 = le32(f->data + 68);
    ndifat = le32(f->data + 72);
    {
        size_t per_sec = f->ssz / 4u;
        size_t total_sectors = f->len / f->ssz;
        size_t dcap;
        if (per_sec < 2) goto bad;
        if (nfatsec > total_sectors || ndifat > total_sectors) goto bad;
        if ((size_t)ndifat > (SIZE_MAX - 109u) / per_sec) goto bad;
        dcap = 109u + (size_t)ndifat * per_sec;
        difat = calloc(dcap, sizeof *difat);
        if (!difat) goto bad;
        for (int i = 0; i < 109; i++) {
            uint32_t v = le32(f->data + 76 + 4 * i);
            if (v < ENDOFCHAIN) difat[nd++] = v;
        }
        for (uint32_t s = difat0, k = 0; s < ENDOFCHAIN && k < ndifat; k++) {
            const uint8_t *sec = cfb_sector(f, s);
            if (!sec) goto bad;
            for (uint32_t i = 0; i + 1 < per_sec; i++) {
                uint32_t v = le32(sec + 4 * i);
                if (v < ENDOFCHAIN) {
                    if (nd >= dcap) goto bad;
                    difat[nd++] = v;
                }
            }
            s = le32(sec + f->ssz - 4);
        }
        if ((size_t)nfatsec > SIZE_MAX / per_sec) goto bad;
        f->nfat = nfatsec * (uint32_t)per_sec;
        if (!f->nfat) goto bad;
        f->fat = malloc(sizeof(uint32_t) * (size_t)f->nfat);
        if (!f->fat) goto bad;
        if (nd < nfatsec) goto bad;
        for (uint32_t i = 0; i < nfatsec; i++) {
            const uint8_t *sec = cfb_sector(f, difat[i]);
            if (!sec) goto bad;
            for (uint32_t j = 0; j < per_sec; j++)
                f->fat[i * (uint32_t)per_sec + j] = le32(sec + 4 * j);
        }
    }
    free(difat); difat = NULL;
    dir = cfb_read_chain(f, dir0, 0, &dlen);
    if (!dir) goto bad;
    f->nents = (uint32_t)(dlen / 128u);
    f->ents = calloc(f->nents ? f->nents : 1, sizeof(CfbEntry));
    if (!f->ents) goto bad;
    for (uint32_t i = 0; i < f->nents; i++) {
        uint8_t *e = dir + 128 * i;
        CfbEntry *x = &f->ents[i];
        uint16_t nl = le16(e + 64);
        int nch = nl >= 2 ? (nl - 2) / 2 : 0;
        if (nch > 63) nch = 63;
        for (int k = 0; k < nch; k++) x->name[k] = (char)le16(e + 2 * k);
        x->name[nch] = 0;
        x->type = e[66];
        x->left = le32(e + 68); x->right = le32(e + 72); x->child = le32(e + 76);
        x->start = le32(e + 116);
        x->size = le32(e + 120);
    }
    free(dir); dir = NULL;
    // mini FAT + mini stream
    if (mfat0 < ENDOFCHAIN) {
        mf = cfb_read_chain(f, mfat0, 0, &mlen);
        if (!mf) goto bad;
        f->nmfat = (uint32_t)(mlen / 4u);
        f->mfat = malloc(sizeof(uint32_t) * (f->nmfat ? f->nmfat : 1));
        if (!f->mfat) goto bad;
        for (uint32_t i = 0; i < f->nmfat; i++) f->mfat[i] = le32(mf + 4 * i);
        free(mf); mf = NULL;
    }
    if (f->nents && f->ents[0].start < ENDOFCHAIN) {
        if (f->ents[0].size > f->len) goto bad;
        f->ministream = cfb_read_chain(f, f->ents[0].start, (size_t)f->ents[0].size, &f->ministream_len);
        if (!f->ministream) goto bad;
    }
    f->refs = 1;
    return f;
bad:
    free(difat); free(dir); free(mf);
    cfb_parts_free(f);
    if (f->mapped) munmap((void *)f->data, f->len);
    free(f);
    return NULL;
}

void cfb_release(Cfb *f) {
    if (!f) return;
    if (f->refs > 1) { f->refs--; return; }
    if (f->mapped) munmap((void *)f->data, f->len);
    cfb_parts_free(f);
    free(f);
}

uint8_t *cfb_stream(Cfb *f, const CfbEntry *e, size_t *len) {
    if (len) *len = 0;
    if (!f || !e || !len) return NULL;
    if (e->size < f->cutoff) {
        size_t sz = (size_t)e->size;
        uint8_t *buf;
        size_t n = 0;
        uint32_t s, guard = 0;
        if (sz > f->len || !f->mfat || !f->ministream) return NULL;
        buf = malloc(sz ? sz : 1);
        if (!buf) return NULL;
        s = e->start;
        while (s < ENDOFCHAIN && n < sz && guard++ < 10000000 && s < f->nmfat) {
            size_t off = (size_t)s * (size_t)f->mssz, k = f->mssz;
            if (off > f->ministream_len) break;
            if (k > f->ministream_len - off) k = f->ministream_len - off;
            if (n + k > sz) k = sz - n;
            if (!k) break;
            memcpy(buf + n, f->ministream + off, k);
            n += k;
            s = f->mfat[s];
        }
        if (n != sz) { free(buf); return NULL; }
        *len = n;
        return buf;
    }
    {
        size_t n = 0;
        uint8_t *buf = cfb_read_chain(f, e->start, (size_t)e->size, &n);
        if (!buf || n != (size_t)e->size) { free(buf); return NULL; }
        *len = n;
        return buf;
    }
}

// find a child of storage entry `parent` by (case-insensitive) name: walk the sibling tree
int cfb_find(Cfb *f, uint32_t idx, const char *name) {
    uint32_t stack[256];
    int sp = 0;
    uint32_t steps = 0;
    if (!f || !name) return -1;
    if (idx < f->nents) stack[sp++] = idx;
    while (sp) {
        uint32_t i = stack[--sp];
        if (i >= f->nents) continue;
        if (++steps > 1000000u) return -1;
        if (!strcasecmp(f->ents[i].name, name)) return (int)i;
        if (sp < 254) {
            uint32_t l = f->ents[i].left, r = f->ents[i].right;
            if (l < f->nents) stack[sp++] = l;
            if (r < f->nents) stack[sp++] = r;
        }
    }
    return -1;
}
