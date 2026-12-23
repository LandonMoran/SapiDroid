/* Normalizer OOM propagation: Anna and SAPI5 word-list helper failures must make the
 * sentence call return -1 instead of silently dropping words. Build with allocation wrappers. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "anna_front.h"
#include "sam_norm.h"

static long fail_at, alloc_calls;
static int did_fail;
void *__real_malloc(size_t);
void *__real_calloc(size_t, size_t);
void *__real_realloc(void *, size_t);
static int fail_now(void)
{
    alloc_calls++;
    if (fail_at > 0 && alloc_calls == fail_at) { did_fail = 1; return 1; }
    return 0;
}
void *__wrap_malloc(size_t n) { return fail_now() ? NULL : __real_malloc(n); }
void *__wrap_calloc(size_t a, size_t b) { return fail_now() ? NULL : __real_calloc(a, b); }
void *__wrap_realloc(void *p, size_t n) { return fail_now() ? NULL : __real_realloc(p, n); }
static void reset_fail(long at) { fail_at = at; alloc_calls = 0; did_fail = 0; }

int sam_pos_process(const sam_lexicon *lex, const sam_lts *lts, sam_node *nodes, int nn, sam_tag_entry *e)
{
    (void)lex; (void)lts; (void)nodes; (void)nn; (void)e;
    return 0;
}

static int anna_sweep(const char *text, int flags)
{
    for (long at = 1; at <= 2000; at++) {
        anna_norm *nm = anna_norm_new(text, flags);
        const anna_token *t = NULL;
        int n = 0, r;
        if (!nm) return 1;
        reset_fail(at);
        r = anna_norm_sentence(nm, &t, &n);
        int failed_now = did_fail;
        reset_fail(0);
        anna_norm_free(nm);
        if (!failed_now) {
            if (r != 1 || n <= 0) {
                fprintf(stderr, "anna normal run failed <%s>: r=%d n=%d\n", text, r, n);
                return 1;
            }
            return 0;
        }
        if (r >= 0) {
            fprintf(stderr, "anna OOM at %ld returned %d for <%s>\n", at, r, text);
            return 1;
        }
    }
    fprintf(stderr, "anna OOM sweep did not terminate for <%s>\n", text);
    return 1;
}

static int sam_sweep(const char *text)
{
    static char dummy[1];
    const sam_lexicon *lex = (const sam_lexicon *)(const void *)dummy;
    const sam_lts *lts = (const sam_lts *)(const void *)dummy;
    for (long at = 1; at <= 2000; at++) {
        sam_norm *nm = sam_norm_new(text);
        sam_sentence out;
        int r;
        if (!nm) return 1;
        memset(&out, 0, sizeof out);
        reset_fail(at);
        r = sam_norm_next(nm, lex, lts, &out);
        int failed_now = did_fail;
        reset_fail(0);
        int nn = out.nn;
        sam_sentence_free(&out);
        sam_norm_free(nm);
        if (!failed_now) {
            if (r != 1 || nn <= 0) {
                fprintf(stderr, "sam normal run failed <%s>: r=%d nn=%d\n", text, r, nn);
                return 1;
            }
            return 0;
        }
        if (r >= 0) {
            fprintf(stderr, "sam OOM at %ld returned %d for <%s>\n", at, r, text);
            return 1;
        }
    }
    fprintf(stderr, "sam OOM sweep did not terminate for <%s>\n", text);
    return 1;
}

int main(void)
{
    static const char *inputs[] = {
        "Hello, this is a latency test. Dr. Smith paid $4.50 on 12/22/2026 at 1:30 pm in Texas 75001.",
        "Monday, December 25, 2004. 1990s '90s 1:23:45 $123.45 1/2 U.S.A. AT&T negative -5.",
        "1 2 3 4 5 6 7 8 9 10, 11 12 13 14 15! 16? 17; 18: 19-20 21/22/2026.",
    };
    int bad = 0;
    for (size_t k = 0; k < sizeof inputs / sizeof *inputs; k++) bad |= anna_sweep(inputs[k], 0);
    bad |= anna_sweep("<speak>Hello <silence msec=\"100\"/> world. <spell>ABC</spell> $5-$10.</speak>", ANNA_NORM_XML);
    for (size_t k = 0; k < sizeof inputs / sizeof *inputs; k++) bad |= sam_sweep(inputs[k]);
    if (bad) { fprintf(stderr, "norm_oom_test: FAILED\n"); return 1; }
    printf("norm_oom_test: ok\n");
    return 0;
}
