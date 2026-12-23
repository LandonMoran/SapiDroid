/* onecore_bounds_host_test - malformed/truncated file inputs must fail safely, never hang or read out of bounds.
 * Link with the OneCore engine sources and run under ASan/UBSan for the strongest check. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>
#include <unistd.h>
#include <pthread.h>
#include <signal.h>
#include <sys/stat.h>
#include <fcntl.h>
#include "zf1_int.h"
#include "zf1_lex.h"
#include "zf2.h"
#include "zb.h"
#include "zb_internal.h"

static char base[256];
static void path_of(char *out, size_t cap, const char *suffix)
{
    snprintf(out, cap, "%s%s", base, suffix);
}
static void wr32(uint8_t *p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
static void wr64(uint8_t *p, uint64_t v) { for (int i = 0; i < 8; i++) p[i] = (uint8_t)(v >> (8 * i)); }

struct fifo_arg { char path[320]; };
static void *fifo_writer(void *a)
{
    const char *path = (const char *)a;
    int fd = open(path, O_WRONLY);
    if (fd >= 0) {
        const char *s = "APM placeholder\n";
        ssize_t r = write(fd, s, strlen(s));
        (void)r;
        close(fd);
    }
    return NULL;
}

static int test_dat(void)
{
    char path[320];
    uint8_t b[256];
    zf1_dat d;
    int rc;
    path_of(path, sizeof path, ".dat");
    memset(b, 0, sizeof b);
    wr32(b, 0x099f9814u);            /* container chunk */
    wr64(b + 32, (uint64_t)0u - 0x28u); /* wrapped payload size */
    FILE *f = fopen(path, "wb");
    if (!f) return 1;
    fwrite(b, 1, sizeof b, f);
    fclose(f);
    rc = zf1_dat_load(&d, path);
    zf1_dat_free(&d);
    unlink(path);
    return rc == 0 ? 1 : 0;
}

static int test_lex(void)
{
    uint8_t *res = calloc(1, 0xa0);
    zf1_lex lx;
    zf1_lexent e;
    zf_char w[2] = { 'a', 0 };
    int rc, hit;
    if (!res) return 1;
    wr32(res + 0x24, 0xa0);
    rc = zf1_lex_init(&lx, res, 0xa0);
    hit = rc == 0 ? zf1_lex_lookup(&lx, w, 1, &e) : 0;
    if (rc == 0) zf1_lex_free(&lx);
    free(res);
    return rc == 0 || hit ? 1 : 0;
}

static int test_zbtap(void)
{
    char path[320];
    uint8_t b[64];
    int n = 0;
    ZbVoice v;
    ZbGolden g;
    int rc;
    path_of(path, sizeof path, ".zbtap");
    memcpy(b + n, "UTT ", 4); wr32(b + n + 4, 8); n += 8; memset(b + n, 0, 8); n += 8;
    memcpy(b + n, "FEAT", 4); wr32(b + n + 4, 8); n += 8; wr32(b + n, 1); wr32(b + n + 4, 4); n += 8;
    FILE *f = fopen(path, "wb");
    if (!f) return 1;
    fwrite(b, 1, (size_t)n, f);
    fclose(f);
    memset(&v, 0, sizeof v);
    v.nfeat = 1;
    v.featcol[0] = 0;
    rc = zb_load_zbtap(path, &v, &g);
    zb_golden_free(&g);
    unlink(path);
    return rc == 0 ? 1 : 0;
}

static int test_fifo(const char *suffix, int ini)
{
    char fifo[320];
    struct fifo_arg a;
    pthread_t th;
    int bad = 0;
    path_of(fifo, sizeof fifo, suffix);
    unlink(fifo);
    if (mkfifo(fifo, 0600) != 0) return 1;
    snprintf(a.path, sizeof a.path, "%s", fifo);
    if (pthread_create(&th, NULL, fifo_writer, a.path) != 0) { unlink(fifo); return 1; }
    if (ini) {
        zf2_voice *v = zf2_voice_load(base);   /* unreadable INI falls back to defaults */
        if (v) zf2_voice_free(v);
    } else {
        char err[128];
        ZbVoice *v = zb_voice_load(base, err, sizeof err);
        if (v) { zb_voice_free(v); bad = 1; }    /* a FIFO is not a seekable APM file */
    }
    pthread_join(th, NULL);
    unlink(fifo);
    return bad;
}

int main(void)
{
    int bad = 0;
    signal(SIGPIPE, SIG_IGN);
    snprintf(base, sizeof base, "/tmp/onecore_bounds_%ld", (long)getpid());
    bad |= test_dat();
    bad |= test_lex();
    bad |= test_zbtap();
    bad |= test_fifo(".INI", 1);
    bad |= test_fifo(".APM", 0);
    unlink(base);
    if (bad) { fprintf(stderr, "onecore_bounds_host_test: FAILED\n"); return 1; }
    printf("onecore_bounds_host_test: ok\n");
    return 0;
}
