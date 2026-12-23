#define _POSIX_C_SOURCE 200809L
/* zf1_dat.c - MSTTSLocEnUS.dat container reader (see notes/frontend.md 1.1).  Portable C99. */
#include "zf1_int.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(__unix__) || defined(__APPLE__) || defined(__ANDROID__)
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#define ZF1_DAT_MMAP 1
#endif

static void walk(zf1_dat *d, size_t o, size_t end, int depth)
{
    if (depth > 16) return;
    while (o <= end && end - o >= 0x28) {
        const uint8_t *h = d->buf + o;
        uint64_t sz64 = zf_rd64(h + 32);
        size_t c = o + 0x28;
        uint32_t t1 = zf_rd32(h);
        size_t sz, next;
        if (sz64 > (uint64_t)(end - c)) return;   /* also rejects wrapped sizes */
        sz = (size_t)sz64;
        if (t1 == 0x099f9814u || t1 == 0x3e13f66au || t1 == 0xe5f704bcu) {
            walk(d, c, c + sz, depth + 1);
        } else if (depth >= 2 && d->nres < 64) {
            zf1_res *r = &d->res[d->nres++];
            memcpy(r->type, h, 16);
            memcpy(r->id, h + 16, 16);
            r->type1 = t1;
            r->id1 = zf_rd32(h + 16);
            r->p = d->buf + c;
            r->n = sz;
        }
        next = c + sz;
        if (next > SIZE_MAX - 7) break;
        next = (next + 7) & ~(size_t)7;
        if (next <= o) break;
        o = next;
    }
}

int zf1_dat_load(zf1_dat *d, const char *path)
{
    FILE *f;
    long n;
    memset(d, 0, sizeof *d);
    if (!path) path = "C:\\Windows\\Speech_OneCore\\Engines\\TTS\\en-US\\MSTTSLocEnUS.dat";
#ifdef ZF1_DAT_MMAP
    {
        int fd = open(path, O_RDONLY);
        if (fd >= 0) {
            struct stat st;
            if (fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0x28 &&
                (uint64_t)st.st_size <= (uint64_t)SIZE_MAX) {
                void *m = mmap(NULL, (size_t)st.st_size, PROT_READ, MAP_PRIVATE, fd, 0);
                if (m != MAP_FAILED) {
                    close(fd);
                    d->buf = (uint8_t *)m;
                    d->size = (size_t)st.st_size;
                    d->mapped = 1;
                    walk(d, 0, d->size, 0);
                    if (d->nres > 0) return 0;
                    zf1_dat_free(d);
                    return -5;
                }
            }
            close(fd);
        }
    }
#endif
    f = fopen(path, "rb");
    if (!f) return -1;
    if (fseek(f, 0, SEEK_END) != 0 || (n = ftell(f)) <= 0x28 || fseek(f, 0, SEEK_SET) != 0) { fclose(f); return -2; }
    if ((uint64_t)n > SIZE_MAX - 16) { fclose(f); return -2; }
    d->buf = (uint8_t *)malloc((size_t)n + 16);
    if (!d->buf) { fclose(f); return -3; }
    if (fread(d->buf, 1, (size_t)n, f) != (size_t)n) { fclose(f); free(d->buf); d->buf = NULL; return -4; }
    fclose(f);
    memset(d->buf + n, 0, 16);
    d->size = (size_t)n;
    walk(d, 0, d->size, 0);
    if (d->nres == 0) { zf1_dat_free(d); return -5; }
    return 0;
}

void zf1_dat_free(zf1_dat *d)
{
#ifdef ZF1_DAT_MMAP
    if (d->mapped) munmap((void *)d->buf, d->size);
    else
#endif
    free(d->buf);
    memset(d, 0, sizeof *d);
}

const uint8_t *zf1_dat_get(const zf1_dat *d, uint32_t type1, uint32_t id1, size_t *size)
{
    int i;
    for (i = 0; i < d->nres; i++)
        if (d->res[i].type1 == type1 && d->res[i].id1 == id1) {
            if (size) *size = d->res[i].n;
            return d->res[i].p;
        }
    if (size) *size = 0;
    return NULL;
}
