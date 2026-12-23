/* Anna audit regressions: malformed voice feature bounds, integer overflow, and null/error-path safety.
 * Run under ASan/UBSan: cc -std=c99 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined ... */
#include "anna_front.h"
#include "anna_internal.h"
#include "anna_lex.h"
#include "anna_tts.h"
#include <assert.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int fails;
static size_t audio_samples;
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "anna_audit_test: FAILED %s:%d: %s\n", __FILE__, __LINE__, #x); fails++; } } while (0)

static void dummy_audio(const int16_t *pcm, size_t n, void *user)
{
    (void)pcm; (void)user;
    audio_samples += n;
}

static void test_select_feature_bounds(void)
{
    anna_voice v;
    anna_unit u;
    anna_node node;
    unsigned char bits[1] = { 1 };
    float tab1[16] = { 0 };
    long chosen = -1;
    anna_unitspec s;
    memset(&v, 0, sizeof v);
    memset(&u, 0, sizeof u);
    memset(&node, 0, sizeof node);
    v.nunits = 1;
    v.units = &u;
    v.type0[0] = -1;
    for (int i = 1; i < 262; i++) v.type0[i] = i < 2 ? 0 : 1;
    v.type0[1] = 0;
    v.type0[2] = 1;
    v.type0[261] = 1;
    v.nnodes = 1;
    v.nodes = &node;
    node.leaf = 1;
    node.lo = 0;
    node.nbits = 1;
    node.bits = bits;
    for (int i = 0; i < 262; i++) v.tree[i] = -1;
    v.tree[1] = 0;
    v.dim[1] = 4;
    v.tab[1] = tab1;
    v.tw = 1.0;
    u.f[1] = 7; /* malformed UNT feature: outside APL dim 4 */
    memset(&s, 0, sizeof s);
    s.type = 1;
    s.f[1] = 3;
    CHECK(anna_select(&v, &s, 1, &chosen) == 0);
    CHECK(chosen == 0);
}

static void test_pitch_offset_overflow(void)
{
    anna_voice v;
    anna_unit dummy;
    anna_unitspec s;
    anna_render_opts o;
    static double hann[5000];
    for (int i = 0; i < 5000; i++) hann[i] = 0.5;
    memset(&v, 0, sizeof v);
    memset(&dummy, 0, sizeof dummy);
    v.units = &dummy;
    v.hann = hann;
    memset(&s, 0, sizeof s);
    s.type = 0;
    s.pause_ms = 1;
    s.pitch = INT_MAX;
    memset(&o, 0, sizeof o);
    o.pitch_offset = 10;
    CHECK(anna_render_sentence_ex(&v, &s, 1, &o, dummy_audio, NULL) == 0);
    memset(&s, 0, sizeof s);
    s.type = 0;
    s.pause_ms = 1;
    s.pitch = INT_MIN;
    o.pitch_offset = -10;
    CHECK(anna_render_sentence_ex(&v, &s, 1, &o, dummy_audio, NULL) == 0);
    /* INT_MIN pause must clamp to 65535 ms without 32-bit long negation overflow. */
    audio_samples = 0;
    memset(&s, 0, sizeof s);
    s.type = 0;
    s.pause_ms = INT_MIN;
    memset(&o, 0, sizeof o);
    CHECK(anna_render_sentence_ex(&v, &s, 1, &o, dummy_audio, NULL) == 0);
    CHECK(audio_samples == 1048560);
}


static void put16(unsigned char *p, unsigned v) { p[0] = (unsigned char)v; p[1] = (unsigned char)(v >> 8); }
static void put32(unsigned char *p, unsigned v) { p[0] = (unsigned char)v; p[1] = (unsigned char)(v >> 8); p[2] = (unsigned char)(v >> 16); p[3] = (unsigned char)(v >> 24); }

static void test_lexicon_lookup_null_out(void)
{
    /* Minimal compressed lexicon: one hash slot -> "a" (word tree bits 0,1) followed by POS tag 2. */
    unsigned char b[176];
    anna_lexicon *x;
    uint16_t w[] = { 'a', 0 };
    anna_pron pr[4];
    memset(b, 0, sizeof b);
    put32(b + 0x30, 1);        /* hsize */
    put32(b + 0x34, 1);        /* hbits */
    put32(b + 0x3c, 30);       /* word codec bytes: 12 + 2*3 + 4*3 */
    put32(b + 0x40, 18);       /* pron codec bytes: 12 + 2 + 4 */
    put32(b + 0x44, 18);       /* POS codec bytes */
    {
        unsigned char *p = b + 0x48;
        put32(p, 3); put32(p + 4, 3); put32(p + 8, 0); /* sym, nodes, root */
        put16(p + 12, 0); put16(p + 14, 'a'); put16(p + 16, 0);
        put16(p + 18, 1); put16(p + 20, 2);   /* root: bit 0 -> leaf 1, bit 1 -> leaf 2 */
        put16(p + 22, 0xffff); put16(p + 24, 0);
        put16(p + 26, 0xffff); put16(p + 28, 0);
        p += 30;
        put32(p, 1); put32(p + 4, 1); put32(p + 8, 0);
        put16(p + 12, 0); put16(p + 14, 0xffff);
        p += 18;
        put32(p, 1); put32(p + 4, 1); put32(p + 8, 0);
        put16(p + 12, 0x1000); put16(p + 14, 0xffff);
    }
    b[0x8a] = 0;  /* hash slot bit 0 = 0 (not empty) */
    b[0x8b] = 2;  /* bit stream: 0 -> 'a', 1 -> 0; then 4-bit tag 2 (bits 2..5 = 0b0100?) */
    b[0x8b] |= 2 << 2; /* tag low bit0=0, bit1=1 => tag 2 */
    x = anna_lexicon_load_mem(b, sizeof b);
    CHECK(x != NULL);
    if (x) {
        CHECK(anna_lexicon_lookup(x, w, pr, 4) == 1);
        CHECK(anna_lexicon_lookup(x, w, NULL, 4) == 0);
        anna_lexicon_free(x);
    }
}

static void test_null_and_error_apis(void)
{
    uint16_t w[] = { 'A', 'B', 'C', 0 };
    uint16_t ph[8];
    char out[16];
    double sc[4];
    char pr[4][1024];
    uint16_t wout[8];
    const anna_token *toks;
    int ntok;
    char err[64];
    unsigned char key[129];

    memset(key, 0, sizeof key);
    CHECK(anna_lts_word(NULL, w, ph, 0) == -1);
    CHECK(anna_lts_word(NULL, w, NULL, 8) == -1);
    CHECK(anna_lts_word(NULL, NULL, ph, 8) == -1);
    CHECK(anna_lts_load_mem(NULL, 64) == NULL);
    CHECK(anna_lts_load(NULL) == NULL);
    CHECK(anna_lts_nbest(NULL, w, sc, pr, 4) == 0);
    CHECK(anna_lts_pronounce(NULL, w, out, sizeof out) == 0);
    CHECK(anna_lts_pronounce(NULL, w, NULL, sizeof out) == 0);
    CHECK(anna_lexicon_load_mem(NULL, 128) == NULL);
    CHECK(anna_lexicon_load(NULL) == NULL);
    CHECK(anna_lexicon_lookup(NULL, w, NULL, 4) == 0);
    CHECK(anna_utf8_to_w("a", NULL, 8) == 0);
    CHECK(anna_utf8_to_w("a", NULL, 0) == 0);
    anna_w_to_utf8(w, NULL, 8);
    anna_w_to_utf8(NULL, out, sizeof out);
    CHECK(out[0] == 0);
    anna_w_to_utf8(w, NULL, 0);
    CHECK(anna_phones_from_string(NULL, wout, 8) == -1);
    CHECK(anna_phones_from_string("aa", NULL, 8) == -1);
    CHECK(anna_phones_from_string("aa", wout, 0) == -1);
    CHECK(anna_lookup_word(NULL, NULL, NULL) == -1);

    CHECK(anna_norm_sentence(NULL, &toks, &ntok) == -1);
    anna_norm_set_userlex(NULL, NULL, NULL);
    anna_mid_reset(NULL);
    anna_mid_set_rand(NULL, 1);
    CHECK(anna_mid_get_rand(NULL) == 0);
    anna_mid_set_rate_factor(NULL, 1.0f);
    anna_mid_set_f38(NULL, 1.0f);
    CHECK(anna_mid_last(NULL) == NULL);
    CHECK(anna_mid_sentence(NULL, NULL, 0, NULL, 0) == -1);
    CHECK(anna_mid_new(NULL, err, sizeof err) == NULL);
    CHECK(anna_mid_new("/nonexistent_anna_mid", NULL, 16) == NULL);

    CHECK(anna_voice_load(NULL, NULL, err, sizeof err) == NULL);
    CHECK(anna_voice_load("/nonexistent_anna_voice", NULL, NULL, 16) == NULL);
    CHECK(anna_decoder_open(NULL, "/nonexistent", key, err, sizeof err) == NULL);
    CHECK(anna_decoder_open("/nonexistent", "/nonexistent", key, NULL, 16) == NULL);
    CHECK(anna_udt_load(NULL, err, sizeof err) == NULL);
    CHECK(anna_udt_load("/nonexistent_anna_udt", NULL, 16) == NULL);
    CHECK(anna_tts_open(NULL, err, sizeof err) == NULL);
    CHECK(anna_tts_open(NULL, NULL, 16) == NULL);
    CHECK(anna_tts_open("/nonexistent_anna_tts", NULL, 16) == NULL);

    {
        anna_voice v;
        anna_unit dummy;
        anna_unitspec s;
        anna_render_opts o;
        memset(&v, 0, sizeof v);
        memset(&dummy, 0, sizeof dummy);
        v.units = &dummy;
        memset(&s, 0, sizeof s);
        s.type = 0;
        s.pause_ms = 1;
        memset(&o, 0, sizeof o);
        CHECK(anna_render_sentence_ex(&v, &s, 1, &o, NULL, NULL) == -1);
        CHECK(anna_render_sentence(&v, &s, 1, 0, NULL, NULL) == -1);
    }
}

int main(void)
{
    test_select_feature_bounds();
    test_pitch_offset_overflow();
    test_lexicon_lookup_null_out();
    test_null_and_error_apis();
    if (fails) {
        fprintf(stderr, "anna_audit_test: FAILED (%d)\n", fails);
        return 1;
    }
    fprintf(stderr, "anna_audit_test: ok\n");
    return 0;
}
