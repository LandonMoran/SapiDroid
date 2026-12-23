/* Corrupt Anna voice data must be rejected without out-of-bounds reads or stack corruption. */
#define _POSIX_C_SOURCE 200809L
#include "../../main/cpp/anna/anna_voice.c"
#include "../../main/cpp/anna/anna_render.c"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

/* render.c references the recording accessor, which this parser/window test does not exercise. */
int anna_decoder_read(anna_decoder *d, long start, long n, int16_t *out)
{
    (void)d; (void)start; (void)n; (void)out;
    return -1;
}

static void write_file(const char *path, const unsigned char *data, size_t n)
{
    FILE *f = fopen(path, "wb");
    assert(f != NULL);
    if (n) assert(fwrite(data, 1, n, f) == n);
    assert(fclose(f) == 0);
}

int main(void)
{
    char path[] = "/tmp/anna_voice_bounds_XXXXXX";
    int fd = mkstemp(path);
    unsigned char buf[0x600];
    anna_voice v;
    assert(fd >= 0);
    close(fd);

    /* APL table offset outside the file. */
    memset(&v, 0, sizeof v);
    memset(buf, 0, sizeof buf);
    buf[8] = 0xff; buf[9] = 0xff; buf[10] = 0xff; buf[11] = 0x7f;
    write_file(path, buf, 64);
    assert(load_apl(&v, path) == -1);
    for (int k = 0; k < 9; k++) { free(v.tab[k]); v.tab[k] = NULL; }

    /* UNT with a non-monotonic type table and unit count outside the file. */
    memset(&v, 0, sizeof v);
    memset(buf, 0, sizeof buf);
    buf[0x14] = 1; /* one unit */
    buf[0x100 + 4] = 5; /* type0[1] > nunits */
    write_file(path, buf, 0x514 + 20);
    assert(load_unt(&v, path) == -1);
    free(v.units);

    /* Short CRT must fail cleanly (and not leak its buffer). */
    memset(&v, 0, sizeof v);
    write_file(path, buf, 16);
    assert(load_crt(&v, path) == -1);
    assert(v.crt == NULL);

    /* Leaf bitset wider than the unit range must not overflow the selection scratch. */
    {
        anna_voice sv;
        anna_unitspec spec;
        anna_node node;
        anna_unit units[2];
        unsigned char bits[16];
        long chosen = -1;
        memset(&sv, 0, sizeof sv);
        memset(&spec, 0, sizeof spec);
        memset(units, 0, sizeof units);
        memset(bits, 0xff, sizeof bits);
        sv.nunits = 2;
        sv.units = units;
        sv.type0[0] = -1;
        for (int i = 1; i < 262; i++) sv.type0[i] = i < 2 ? (i - 1) * 2 : 2;
        sv.nnodes = 1;
        sv.nodes = &node;
        memset(&node, 0, sizeof node);
        node.leaf = 1;
        node.lo = 0;
        node.nbits = 100;
        node.bits = bits;
        for (int i = 0; i < 262; i++) sv.tree[i] = -1;
        sv.tree[1] = 0;
        spec.type = 1;
        assert(anna_select(&sv, &spec, 1, &chosen) == 0);
        assert(chosen >= 0 && chosen < 2);
    }

    /* A single long pitch epoch with W = 1778 must not overrun the 1800-entry window buffer. */
    {
        anna_voice pv;
        signed char wih[14];
        int16_t in[20000];
        pcmbuf out = {0};
        double hann[5000];
        memset(&pv, 0, sizeof pv);
        for (int i = 0; i < 5000; i++) hann[i] = 0.5;
        pv.hann = hann;
        memset(wih, 0x7f, sizeof wih);
        memset(in, 0, sizeof in);
        assert(psola(&pv, in, 20000, wih, (long)sizeof wih, 0, -20, &out) == 0);
        assert(out.n > 0);
        free(out.d);
    }

    unlink(path);
    return 0;
}
