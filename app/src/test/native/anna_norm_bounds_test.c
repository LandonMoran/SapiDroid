/* Anna normalizer hardening: null inputs and fragment state after a failed lookahead. */
#define _POSIX_C_SOURCE 200809L
#include "../../main/cpp/anna/anna_front.h"
#include <stdio.h>
#include <string.h>

static int fails;

static void check(const char *text, int flags, int want_n, int want_silence)
{
    anna_norm *nm = anna_norm_new(text, flags);
    const anna_token *t = NULL;
    int n = 0, last_n = 0, r, guard = 0, silence = 0, i, last_silence = 0;
    if (!nm) {
        fprintf(stderr, "new failed for <%s>\n", text);
        fails++;
        return;
    }
    while ((r = anna_norm_sentence(nm, &t, &n)) > 0 && ++guard < 20) {
        last_n = n;
        last_silence = 0;
        for (i = 0; i < n; i++) if (t[i].kind == 2) last_silence++;
        silence += last_silence;
    }
    if (r < 0) {
        fprintf(stderr, "sentence failed for <%s>\n", text);
        fails++;
    } else if (want_n >= 0 && (guard != 1 || last_n != want_n || silence != want_silence)) {
        fprintf(stderr, "<%s>: sentences=%d last_n=%d silence=%d (want 1,%d,%d)\n",
                text, guard, last_n, silence, want_n, want_silence);
        fails++;
    }
    anna_norm_free(nm);
}

int main(void)
{
    const anna_token *t;
    int n;
    anna_norm *nm;

    /* Public constructors must reject a null text pointer instead of crashing. */
    if (anna_norm_new(NULL, 0) != NULL) {
        fprintf(stderr, "anna_norm_new(NULL) did not return NULL\n");
        fails++;
    }
    nm = anna_norm_new_w(NULL, 0, 0);
    if (nm != NULL) {
        fprintf(stderr, "anna_norm_new_w(NULL) did not return NULL\n");
        fails++;
        anna_norm_free(nm);
    }

    /* A state abbreviation followed by a special XML fragment: the failed ZIP lookahead must
     * not lose the following <silence>; the fragment cursor has to be restored. */
    check("<speak>TX<silence msec=\"100\"/></speak>", ANNA_NORM_XML, 5, 1);
    check("<speak>TX <silence msec=\"100\"/> hello</speak>", ANNA_NORM_XML, 6, 1);
    check("TX", 0, 2, 0);
    check("TX 75001", 0, 7, 0);

    /* Normal sentence still starts and ends as before. */
    nm = anna_norm_new("Hello world.", 0);
    if (!nm) {
        fprintf(stderr, "new failed for plain text\n");
        fails++;
    } else {
        if (anna_norm_sentence(nm, &t, &n) != 1 || n != 3) {
            fprintf(stderr, "plain sentence changed (n=%d)\n", n);
            fails++;
        }
        anna_norm_free(nm);
    }
    if (fails) {
        fprintf(stderr, "anna_norm_bounds_test: FAILED (%d)\n", fails);
        return 1;
    }
    fprintf(stderr, "anna_norm_bounds_test: ok\n");
    return 0;
}
