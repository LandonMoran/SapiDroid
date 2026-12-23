/* SAPI 4 tags and text normalization must reject oversized tags safely and never overflow buffers.
 * Needs the voice data directory in TTS_BENCH_SAPI4_DIR; skips when it is not present. */
#include "sapi4tts.h"
#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int sink(const int16_t *pcm, size_t n, void *user) { (void)pcm; (void)n; (void)user; return 0; }

int main(void) {
    char err[256], path[1200];
    const char *dir = getenv("TTS_BENCH_SAPI4_DIR");
    s4_engine *e;
    char big[600];
    if (!dir || !*dir) return 0;
    snprintf(path, sizeof path, "%s/msttssyn.dll", dir);
    if (s4_init(path) < 0) return 0;
    e = s4_open(dir, "Sam", err, sizeof err);
    if (!e) return 0;
    assert(s4_speak(e, " hello world", 0, sink, NULL) == 0);
    assert(s4_speak(e, "          hello", 0, sink, NULL) == 0);
    memset(big, 'a', sizeof big - 1); big[sizeof big - 1] = 0;
    {
        char text[700];
        snprintf(text, sizeof text, "\\Chr=\"%s\"\\", big);
        s4_speak(e, text, S4_TAGGED, sink, NULL);
        snprintf(text, sizeof text, "\\%s\\", big);
        s4_speak(e, text, S4_TAGGED, sink, NULL);
    }
    {
        char text[1200];
        size_t p = 0;
        memcpy(text + p, "\\Chr=\"a\"", 9); p += 9;
        for (int i = 0; i < 50 && p + 5 < sizeof text; i++) { memcpy(text + p, ",\"a\"", 4); p += 4; }
        text[p++] = '\\'; text[p] = 0;
        s4_speak(e, text, S4_TAGGED, sink, NULL);
    }
    {
        char text[256];
        text[0] = 0x1b;
        strcpy(text + 1, "N1 ");
        s4_speak(e, text, 0, sink, NULL);
    }
    s4_close(e);
    return 0;
}
