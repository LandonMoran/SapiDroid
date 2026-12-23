/* Malformed compound files must be rejected without large allocations or out-of-bounds reads. */
#include "../../main/cpp/sapi4/src/cfb.c"
#include <assert.h>

static void put16(uint8_t *p, unsigned v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }
static void put32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }

int main(void) {
    static const uint8_t sig[8] = { 0xD0, 0xCF, 0x11, 0xE0, 0xA1, 0xB1, 0x1A, 0xE1 };
    uint8_t b[512];
    Cfb *f;

    memset(b, 0, sizeof b);
    assert(cfb_open_mem(b, 10) == NULL);
    assert(cfb_open_mem(b, sizeof b) == NULL);

    memcpy(b, sig, 8);
    put16(b + 30, 9); put16(b + 32, 6);
    assert(cfb_open_mem(b, sizeof b) == NULL); /* no FAT sectors / directory */

    memcpy(b, sig, 8);
    put16(b + 30, 99); put16(b + 32, 6);
    f = cfb_open_mem(b, sizeof b);
    assert(f == NULL);

    memcpy(b, sig, 8);
    put16(b + 30, 9); put16(b + 32, 6);
    put32(b + 44, 0xffffffffu); /* absurd FAT sector count */
    assert(cfb_open_mem(b, sizeof b) == NULL);

    memcpy(b, sig, 8);
    put16(b + 30, 9); put16(b + 32, 6);
    put32(b + 72, 0xffffffffu); /* absurd DIFAT sector count */
    assert(cfb_open_mem(b, sizeof b) == NULL);

    return 0;
}
