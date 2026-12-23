/* set_effect must keep the old engine intact when reloading the voice fails. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "sam.h"
#include "sam4fx.h"
#include "sam_tts.h"

static int fail_new, freed, made;
static int old_engine, new_engine;
sam_tts *sam_tts_new(const char *spd, const char *lex, const char *lts, const sam_params *p, char *err, size_t errlen) {
    (void)spd; (void)lex; (void)lts; (void)p;
    if (fail_new) { if (err && errlen) snprintf(err, errlen, "fail"); return NULL; }
    made++;
    return (sam_tts *)&new_engine;
}
void sam_tts_free(sam_tts *t) { if (t) freed++; }
int sam4fx_lookup(const char *name, int *preset, int *monotone, int *whisper) {
    if (!strcmp(name, "hall")) { *preset = 3; *monotone = 0; *whisper = 0; return 0; }
    if (!strcmp(name, "whisper")) { *preset = 0; *monotone = 0; *whisper = 1; return 0; }
    return -1;
}
#include "../../main/cpp/sapi5/sam_tts.c"
#include <assert.h>

int main(void) {
    sam_speech t;
    memset(&t, 0, sizeof t);
    t.eng = (sam_tts *)&old_engine;
    t.volume = 100;
    t.p.monotone = 0; t.p.whisper = 0;
    strcpy(t.spd, "a"); strcpy(t.lex, "b"); strcpy(t.lts, "c");
    fail_new = 1;
    assert(sam_tts_set_effect(&t, "hall") == -1);
    assert(t.eng == (sam_tts *)&old_engine && freed == 0 && made == 0);
    assert(t.fx_preset == 0 && t.fx_on == 0 && !t.p.monotone && !t.p.whisper);
    fail_new = 0;
    assert(sam_tts_set_effect(&t, "hall") == 0);
    assert(t.eng == (sam_tts *)&new_engine && freed == 1 && made == 1);
    assert(t.fx_preset == 3 && t.fx_on == 1);
    assert(sam_tts_set_effect(&t, "hall") == 0 && made == 1 && freed == 1);
    assert(sam_tts_set_effect(&t, "unknown") == -1 && made == 1 && freed == 1);
    assert(sam_tts_set_effect(NULL, "hall") == -1);
    return 0;
}
