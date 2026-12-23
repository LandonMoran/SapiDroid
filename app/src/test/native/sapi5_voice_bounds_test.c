/* Corrupt .spd headers/offsets must be rejected; invalid synthesis arguments must fail cleanly. */
#include "sam.h"
#include <assert.h>
#include <string.h>

static void put32(unsigned char *p, unsigned v) { p[0] = (unsigned char)v; p[1] = (unsigned char)(v >> 8); p[2] = (unsigned char)(v >> 16); p[3] = (unsigned char)(v >> 24); }

int main(void) {
    unsigned char b[0x500];
    char err[128];
    sam_voice *v;
    sam_segment g;

    memset(b, 0, sizeof b);
    b[0] = 'D'; b[1] = 'a'; b[2] = 't'; b[3] = 'a'; b[6] = 1;
    assert(sam_voice_load_mem(b, 0x100, err, sizeof err) == NULL);

    /* valid section bounds but sine/window/noise offsets are outside the synth section */
    put32(b + 0x18 + 24, 0x40); put32(b + 0x1c + 24, 0x4b0);
    put32(b + 0x40, 22050); put32(b + 0x40 + 0x498, 20); put32(b + 0x40 + 0x49c, 512);
    put32(b + 0x40 + 0x4a0, 9); put32(b + 0x40 + 0x490, 0);
    assert(sam_voice_load_mem(b, sizeof b, err, sizeof err) == NULL);

    /* fft_log2 out of range must not shift by an invalid amount */
    put32(b + 0x40 + 0x4a0, 99);
    assert(sam_voice_load_mem(b, sizeof b, err, sizeof err) == NULL);

    /* bad unit table range */
    put32(b + 0x40 + 0x4a0, 9);
    put32(b + 0x40 + 0x494, 0x7fffffff);
    assert(sam_voice_load_mem(b, sizeof b, err, sizeof err) == NULL);

    assert(sam_synth_new(NULL, NULL) == NULL);
    assert(sam_synth_segment(NULL, NULL, NULL, NULL) == -1);
    memset(&g, 0, sizeof g);
    assert(sam_synth_segment(NULL, &g, NULL, NULL) == -1);
    assert(sam_unit_decode(NULL, 0, NULL, NULL) == -1);
    v = NULL;
    (void)v;
    return 0;
}
