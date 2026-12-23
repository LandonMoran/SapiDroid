/* SAPI 5 audit regressions: malformed/truncated lookup files, null API inputs,
 * and sam_segment knot-count validation. Run with ASan/UBSan. */
#include <assert.h>
#include <stdio.h>
#include <string.h>

#include "../../main/cpp/sapi5/sam.c"
#include "../../main/cpp/sapi5/sam_lex.c"
#include "../../main/cpp/sapi5/sam_morph.c"
#include "../../main/cpp/sapi5/sam_norm.c"
#include "../../main/cpp/sapi5/sam4fx.c"

int sam_pos_process(const sam_lexicon *lex, const sam_lts *lts, sam_node *nodes, int nn, sam_tag_entry *e)
{
    (void)lex; (void)lts; (void)nodes; (void)nn; (void)e;
    return 0;
}

static void put32(unsigned char *p, unsigned v)
{
    p[0] = (unsigned char)v;
    p[1] = (unsigned char)(v >> 8);
    p[2] = (unsigned char)(v >> 16);
    p[3] = (unsigned char)(v >> 24);
}

static void dummy_cb(const int16_t *pcm, size_t n, void *user)
{
    (void)pcm; (void)n; (void)user;
}

int main(void)
{
    unsigned char badlex[0x48];
    unsigned char badlts[0x36];
    char err[128];
    sam_pron pr[2];
    sam_lookup lk;

    /* Header-only lexicon must fail cleanly instead of reading the huffman section. */
    memset(badlex, 0, sizeof badlex);
    put32(badlex + 0x30, 1);
    put32(badlex + 0x34, 1);
    assert(sam_lexicon_load_mem(badlex, sizeof badlex) == NULL);

    /* Truncated LTS output-symbol table must fail cleanly. */
    memset(badlts, 0, sizeof badlts);
    put32(badlts + 0x25, 1);   /* n_letters */
    put32(badlts + 0x29, 0);   /* letter offset 0 */
    put32(badlts + 0x2D, 1);   /* letter table size 1 */
    badlts[0x31] = 'a';        /* letter table data */
    put32(badlts + 0x32, 1);   /* n_outputs, but its table is truncated */
    assert(sam_lts_load_mem(badlts, sizeof badlts) == NULL);

    assert(sam_lexicon_load(NULL) == NULL);
    assert(sam_lts_load(NULL) == NULL);
    assert(sam_lexicon_load_mem(NULL, 16) == NULL);
    assert(sam_lts_load_mem(NULL, 16) == NULL);
    memset(pr, 0, sizeof pr);
    assert(sam_lexicon_lookup(NULL, "a", pr, 2) == 0);
    assert(sam_lexicon_lookup(NULL, NULL, NULL, 2) == 0);
    assert(sam_lts_pronounce(NULL, "a", pr, 2) == 0);
    memset(&lk, 0, sizeof lk);
    assert(sam_word_lookup_pos(NULL, NULL, NULL, 0, &lk) == 0);
    assert(sam_word_lookup_pos(NULL, NULL, "a", 0, NULL) == 0);

    assert(sam_voice_load(NULL, err, sizeof err) == NULL);
    assert(sam_voice_load_mem(NULL, 16, err, sizeof err) == NULL);
    assert(sam_voice_rate(NULL) == 0);
    assert(sam_voice_units(NULL) == 0);
    assert(sam_synth_new(NULL, NULL) == NULL);
    assert(sam_synth_chunk_pos(NULL) == 0);
    sam_synth_chunk_reset(NULL);

    assert(sam_norm_new(NULL) == NULL);
    {
        sam_sentence sent;
        memset(&sent, 0, sizeof sent);
        assert(sam_norm_next(NULL, NULL, NULL, &sent) < 0);
        sam_sentence_free(NULL);
    }

    {
        int preset = 0, mono = 0, whisper = 0;
        assert(sam4fx_lookup(NULL, &preset, &mono, &whisper) < 0);
        assert(sam4fx_lookup("none", NULL, &mono, &whisper) < 0);
        sam4fx_process(NULL, NULL, 8);
        sam4fx_process_s16(NULL, NULL, 8);
    }

    /* n_knots above SAM_MAX_KNOTS must be rejected before the speed/rate loops
     * touch t[20..23] (which overlap f0[0..3] in sam_segment). */
    {
        sam_voice v;
        sam_synth s;
        sam_segment g;
        int i;
        memset(&v, 0, sizeof v);
        v.rate = 22050;
        v.order = 20;
        v.fft_n = 512;
        v.fft_log2 = 9;
        v.n_units = 0;
        memset(&s, 0, sizeof s);
        s.v = &v;
        sam_params_default(&s.p);
        s.p.speed = 2.0f;
        memset(&g, 0, sizeof g);
        g.unit = 1;
        g.dur = 0.05f;
        g.n_knots = 24;
        for (i = 0; i < SAM_MAX_KNOTS; i++) {
            g.t[i] = 0.001f * (float)i;
            g.f0[i] = 120.0f;
            g.amp[i] = 1.0f;
        }
        assert(sam_synth_segment(&s, &g, dummy_cb, NULL) < 0);
        for (i = 0; i < 4; i++) assert(g.f0[i] == 120.0f);
    }

    printf("sapi5_audit_test: ok\n");
    return 0;
}
