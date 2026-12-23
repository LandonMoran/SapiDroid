/* SAPI 5 front-end tree bounds: malformed silph must not form negative bit indices. */
#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "../../main/cpp/sapi5/sam_front.c"

static uint8_t sec0[0x40];
static uint8_t sec2[0x400];

const uint8_t *sam_voice_section(const sam_voice *v, int index, uint32_t *size)
{
    (void)v;
    if (size) *size = 0;
    if (index == 0) { if (size) *size = sizeof sec0; return sec0; }
    if (index == 2) { if (size) *size = sizeof sec2; return sec2; }
    return NULL;
}

static void put32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24);
}
static void put16(uint8_t *p, uint16_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); }

int main(void)
{
    sam_tts t;
    int dummy = 0;
    memset(&t, 0, sizeof t);
    t.voice = (sam_voice *)&dummy;

    memset(sec0, 0, sizeof sec0);
    put32(sec0 + 0x1C, 0x20);   /* phone-name table */
    put32(sec0 + 0x20, 0x30);   /* phone 0 -> name at 0x30 */
    memcpy(sec0 + 0x30, "SIL", 4);

    memset(sec2, 0, sizeof sec2);
    put32(sec2 + 0x04, 64);             /* half */
    put32(sec2 + 0x1C, 0);              /* lb base */
    put32(sec2 + 0x28, 0xFA0A1F00u);    /* silph: -100000000 */
    put16(sec2 + 0x134 + 8, 1);         /* root for phone 1 nonzero */
    put32(sec2 + 0x13C + 4, 0x200);     /* nodes offset */
    put32(sec2 + 0x200, 0x240);         /* node ql offset */
    put16(sec2 + 0x204, 0);             /* yes >= 0: internal node */
    put16(sec2 + 0x206, 0);             /* next node */
    put16(sec2 + 0x240, 0);             /* query 0 */
    put16(sec2 + 0x242, 0xFFFF);        /* query terminator */
    put32(sec2 + 0x338, 0x180);         /* qbase */
    put32(sec2 + 0x33C, 16);            /* qwords */
    put32(sec2 + 0x180, 0xFF);          /* row's first word passes posbits=1 */

    assert(tree_leaf(&t, 1, 0, 0, 1) == -1);
    printf("sapi5_front_audit_test: ok\n");
    return 0;
}
