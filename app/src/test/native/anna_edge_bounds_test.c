/* Edge-case regressions for corrupt Anna data and XML/number inputs. */
#define _POSIX_C_SOURCE 200809L
#include "../../main/cpp/anna/anna_dec_wmav.c"
#include "../../main/cpp/anna/anna_internal.h"
#include "../../main/cpp/anna/anna_front.h"
#include "../../main/cpp/anna/anna_lex.h"
#include <assert.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static void put32(unsigned char *p, unsigned v)
{
    p[0] = (unsigned char)v; p[1] = (unsigned char)(v >> 8);
    p[2] = (unsigned char)(v >> 16); p[3] = (unsigned char)(v >> 24);
}

static void write_file(const char *path, const void *data, size_t n)
{
    FILE *f = fopen(path, "wb");
    assert(f != NULL);
    if (n) assert(fwrite(data, 1, n, f) == n);
    assert(fclose(f) == 0);
}

static void check_norm(const char *text, int flags)
{
    anna_norm *nm = anna_norm_new(text, flags);
    const anna_token *t;
    int n, guard = 0;
    assert(nm != NULL);
    while (anna_norm_sentence(nm, &t, &n) > 0) {
        assert(n >= 0);
        assert(++guard < 1000);
        (void)t;
    }
    anna_norm_free(nm);
}

int main(void)
{
    /* codec_init: 17 frames all coded as V=0 must not overflow vbm[25]. */
    {
        wv_dec d;
        unsigned char fmt[128];
        memset(fmt, 0, sizeof fmt);
        codec_init(&d, fmt);
        assert(d.vbm[0] == 0 && d.vbm[1] == 1 && d.vbm[2] == 2);
        assert(d.vbm[3] == -1 && d.vbm[21] == -1);
    }

    /* candidates(): a leaf with lo = INT_MIN must not overflow the range check. */
    {
        anna_voice sv;
        anna_unitspec spec;
        anna_node node;
        anna_unit units[1];
        unsigned char bits[1] = { 1 };
        long chosen = -1;
        memset(&sv, 0, sizeof sv);
        memset(&spec, 0, sizeof spec);
        memset(units, 0, sizeof units);
        sv.nunits = 1;
        sv.units = units;
        sv.type0[0] = -1;
        for (int i = 1; i < 262; i++) sv.type0[i] = i < 2 ? (i - 1) : 1;
        sv.nnodes = 1;
        sv.nodes = &node;
        memset(&node, 0, sizeof node);
        node.leaf = 1;
        node.lo = INT_MIN;
        node.nbits = 1;
        node.bits = bits;
        for (int i = 0; i < 262; i++) sv.tree[i] = -1;
        sv.tree[1] = 0;
        spec.type = 1;
        assert(anna_select(&sv, &spec, 1, &chosen) == 0);
        assert(chosen < 0);
    }

    /* anna_udt_load: a unit index above 260 is invalid. */
    {
        char path[] = "/tmp/anna_edge_udt_XXXXXX";
        int fd = mkstemp(path);
        unsigned char b[64];
        char err[128];
        anna_udt *u;
        assert(fd >= 0);
        close(fd);
        memset(b, 0, sizeof b);
        memcpy(b, "UDT", 3);
        put32(b + 4, 1);
        put32(b + 8, 1);
        b[12 + 0] = 0x09; b[12 + 1] = 0x04; /* lang = 0x409 */
        b[12 + 2] = 5; b[12 + 3] = 1;       /* idx = 261 */
        put32(b + 12 + 12, 0);               /* type = 0 */
        put32(b + 12 + 24, 2);               /* blob size */
        write_file(path, b, 12 + 24 + 4 + 2);
        u = anna_udt_load(path, err, sizeof err);
        assert(u == NULL);
        unlink(path);
    }

    /* Malformed LTS string-table offset must be rejected. */
    {
        unsigned char lts[64];
        memset(lts, 0, sizeof lts);
        put32(lts + 0, 12); put32(lts + 4, 0); put32(lts + 8, 0);       /* letters: empty */
        put32(lts + 12, 20); put32(lts + 16, 1);                        /* phones: 1 entry */
        put32(lts + 20, 5); put32(lts + 24, 4);                         /* offset 5 > payload */
        put32(lts + 32, 0); put32(lts + 36, 0);                         /* nls, wls */
        put32(lts + 40, 0); put32(lts + 44, 0);                         /* nps, wps */
        put32(lts + 48, 8); put32(lts + 52, 0);                         /* questions: empty */
        assert(anna_lts_load_mem(lts, 56) == NULL);
    }

    /* Huge XML numbers must not signed-overflow; deep nesting must stay consistent. */
    check_norm("<silence msec=\"99999999999999999999\"/>hello", ANNA_NORM_XML);
    check_norm("<silence msec=\"-99999999999999999999\"/>hello", ANNA_NORM_XML);
    check_norm("<rate speed=\"99999999999999999999\"/>hello", ANNA_NORM_XML);
    {
        char deep[70 * 7 + 70 * 8 + 32];
        size_t p = 0;
        for (int i = 0; i < 70; i++) { memcpy(deep + p, "<emph>", 6); p += 6; }
        memcpy(deep + p, "hello", 5); p += 5;
        for (int i = 0; i < 70; i++) { memcpy(deep + p, "</emph>", 7); p += 7; }
        deep[p] = 0;
        check_norm(deep, ANNA_NORM_XML);
    }
    return 0;
}
