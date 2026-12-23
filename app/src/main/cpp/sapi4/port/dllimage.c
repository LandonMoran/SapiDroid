// The portable build's view of msttssyn.dll's data (see dllimage.h): the DLL's sections mapped at their
// offsets. Pointer-holding dwords (globals in .data, tables in .rdata) get a table of host pointers,
// one slot per aligned dword, initialised from the base relocations (or the blob's slot list).
#include "dllimage.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PREF_BASE 0x63670000u
#define MAX_IMAGE_SIZE (64u * 1024u * 1024u)
#define MAX_SECTIONS 16u
#define MAX_SLOTS 4000000u

uint8_t *decomp_image_base;
uint32_t decomp_image_size;
void **decomp_ptr_slots;
static uint32_t *slot_list, nslot_list;
static DllBlobSection sec_list[16];
static uint32_t nsec_list;

static uint32_t rd16(const uint8_t *p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8; }
static uint32_t rd32(const uint8_t *p) { return rd16(p) | rd16(p + 2) << 16; }
static int in_range(size_t off, size_t len, size_t size) { return off <= size && len <= size - off; }

static void reset_image(void) {
    free(decomp_image_base); decomp_image_base = NULL;
    free(decomp_ptr_slots); decomp_ptr_slots = NULL;
    free(slot_list); slot_list = NULL;
    nslot_list = 0;
    nsec_list = 0;
    decomp_image_size = 0;
}

int dll_image_load(const char *path) {
    FILE *f;
    long n;
    uint8_t *file = NULL;
    uint32_t pe, nsec, optsize, base, image_size, rel_va, rel_size;
    const uint8_t *coff, *opt, *sec;
    int ok = 0;
    if (!path) return 0;
    f = fopen(path, "rb");
    if (!f) return 0;
    if (fseek(f, 0, SEEK_END) != 0) { fclose(f); return 0; }
    n = ftell(f);
    if (n < 0x40 || n > (long)MAX_IMAGE_SIZE) { fclose(f); return 0; }
    if (fseek(f, 0, SEEK_SET) != 0) { fclose(f); return 0; }
    file = malloc((size_t)n);
    if (!file || fread(file, 1, (size_t)n, f) != (size_t)n) { fclose(f); free(file); return 0; }
    fclose(f);
    reset_image();
    pe = rd32(file + 0x3c);
    if (!in_range(pe, 24, (size_t)n) || memcmp(file + pe, "PE\0\0", 4)) goto out;
    coff = file + pe + 4;
    opt = coff + 20;
    nsec = rd16(coff + 2);
    optsize = rd16(coff + 16);
    if (nsec > MAX_SECTIONS || optsize < 144 || !in_range((size_t)(opt - file), optsize, (size_t)n)) goto out;
    base = rd32(opt + 28);
    if (base != PREF_BASE) goto out;
    image_size = rd32(opt + 56);
    if (image_size == 0 || image_size > MAX_IMAGE_SIZE) goto out;
    if (!in_range((size_t)(opt - file) + optsize, (size_t)nsec * 40u, (size_t)n)) goto out;
    decomp_image_size = image_size;
    decomp_image_base = calloc(1, decomp_image_size);
    decomp_ptr_slots = calloc((size_t)decomp_image_size / 4u + 1u, sizeof(void *));
    if (!decomp_image_base || !decomp_ptr_slots) goto out;
    sec = opt + optsize;
    for (uint32_t i = 0; i < nsec; i++, sec += 40) {
        uint32_t vsize = rd32(sec + 8), va = rd32(sec + 12), rsize = rd32(sec + 16), raw = rd32(sec + 20);
        uint32_t len = rsize < vsize ? rsize : vsize;
        if (in_range(va, len, decomp_image_size) && in_range(raw, len, (size_t)n))
            memcpy(decomp_image_base + va, file + raw, len);
        if (nsec_list < MAX_SECTIONS && (!memcmp(sec, ".rdata", 7) || !memcmp(sec, ".data", 6)))
            sec_list[nsec_list++] = (DllBlobSection){ va, len, decomp_image_base + va };
    }
    // the pointer slots: every relocated (aligned) dword becomes a host pointer into the base image
    rel_va = rd32(opt + 96 + 5 * 8);
    rel_size = rd32(opt + 96 + 5 * 8 + 4);
    if (!in_range(rel_va, rel_size, decomp_image_size)) goto out;
    for (uint32_t off = 0; off + 8 <= rel_size;) {
        const uint8_t *blk = decomp_image_base + rel_va + off;
        uint32_t page = rd32(blk), size = rd32(blk + 4);
        if (size < 8 || size > rel_size - off) break;
        for (uint32_t e = 8; e + 2 <= size; e += 2) {
            uint32_t ent = rd16(blk + e);
            uint64_t at64;
            uint32_t at_off, v, *sl;
            if ((ent >> 12) != 3) continue;
            at64 = (uint64_t)page + (ent & 0xfff);
            if (at64 + 4u > decomp_image_size) continue;
            at_off = (uint32_t)at64;
            if ((at_off & 3)) continue;
            v = rd32(decomp_image_base + at_off);
            if (v >= PREF_BASE && v - PREF_BASE < decomp_image_size) {
                if (nslot_list >= MAX_SLOTS) goto out;
                sl = realloc(slot_list, ((size_t)nslot_list + 1u) * sizeof *slot_list);
                if (!sl) goto out;
                slot_list = sl;
                decomp_ptr_slots[at_off / 4u] = decomp_image_base + (v - PREF_BASE);
                slot_list[nslot_list++] = at_off;
            }
        }
        off += size;
    }
    ok = 1;
out:
    free(file);
    if (!ok) reset_image();
    return ok;
}

int dll_image_use(const DllBlob *b) {
    if (!b || !b->image_size || b->image_size > MAX_IMAGE_SIZE || b->nsections > MAX_SECTIONS || !b->sections) return 0;
    if (b->nslots > MAX_SLOTS || (b->nslots && !b->slots)) return 0;
    for (uint32_t i = 0; i < b->nsections; i++)
        if (!b->sections[i].data || !in_range(b->sections[i].va, b->sections[i].size, b->image_size)) return 0;
    for (uint32_t i = 0; i < b->nslots; i++)
        if ((b->slots[i] & 3) || !in_range(b->slots[i], 4, b->image_size)) return 0;
    reset_image();
    decomp_image_size = b->image_size;
    decomp_image_base = calloc(1, decomp_image_size);
    decomp_ptr_slots = calloc((size_t)decomp_image_size / 4u + 1u, sizeof(void *));
    if (!decomp_image_base || !decomp_ptr_slots) { reset_image(); return 0; }
    for (uint32_t i = 0; i < b->nsections; i++)
        memcpy(decomp_image_base + b->sections[i].va, b->sections[i].data, b->sections[i].size);
    for (uint32_t i = 0; i < b->nslots; i++) {
        uint32_t at = b->slots[i];
        uint32_t v = rd32(decomp_image_base + at);
        if (v < PREF_BASE || v - PREF_BASE >= decomp_image_size) { reset_image(); return 0; }
        decomp_ptr_slots[at / 4u] = decomp_image_base + (v - PREF_BASE);
    }
    return 1;
}

DllBlob dll_image_blob(void) {
    return (DllBlob){ decomp_image_size, nsec_list, sec_list, nslot_list, slot_list };
}

void *decomp_dll_data(uint32_t addr) {
    if (!decomp_image_base || addr < PREF_BASE || addr - PREF_BASE >= decomp_image_size) {
        fprintf(stderr, "dll_data: %08x outside the image\n", addr);
        abort();
    }
    return decomp_image_base + (addr - PREF_BASE);
}

void **decomp_dll_ptr(uint32_t addr) {
    if (!decomp_ptr_slots || addr < PREF_BASE || addr - PREF_BASE >= decomp_image_size || ((addr - PREF_BASE) & 3)) {
        fprintf(stderr, "dll_ptr: %08x not a dword of the image\n", addr);
        abort();
    }
    return &decomp_ptr_slots[(addr - PREF_BASE) / 4];
}
