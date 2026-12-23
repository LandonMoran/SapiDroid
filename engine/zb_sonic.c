/* zb_sonic.c - the time-scale modification library embedded in MSTTSEngine_OneCore.dll (CRateChangerSonic,
 * FUN_180085590 .. FUN_180086440). It is the open-source "Sonic" algorithm (pitch-synchronous overlap-add); this
 * file transcribes the compiled engine behaviour (16-bit samples, mono, pitch = rate = volume = 1, quality 0,
 * no chord pitch), including its 32-bit unsigned AMDF arithmetic and integer overlap-add. */
#include <stdlib.h>
#include <string.h>
#include "zb_sonic.h"

struct ZbSonic {
    short *in, *out, *down;
    int incap, outcap;
    int nin, nout;
    float speed;
    int minp, maxp, maxreq, remain, prevperiod, prevmindiff, rate;
};

ZbSonic *zb_sonic_create(int rate)
{
    ZbSonic *s;
    if (rate <= 0) return NULL;
    s = (ZbSonic *)calloc(1, sizeof *s);
    if (!s) return NULL;
    s->rate = rate;
    s->minp = rate / 400;
    s->maxp = rate / 65;
    s->maxreq = 2 * s->maxp;
    s->incap = s->outcap = s->maxreq;
    s->in = (short *)calloc((size_t)s->incap, 2);
    s->out = (short *)calloc((size_t)s->outcap, 2);
    s->down = (short *)calloc((size_t)s->maxreq, 2);
    s->speed = 1.0f;
    if (!s->in || !s->out || !s->down) { zb_sonic_free(s); return NULL; }
    return s;
}

void zb_sonic_free(ZbSonic *s)
{
    if (!s) return;
    free(s->in); free(s->out); free(s->down); free(s);
}

void zb_sonic_set_speed(ZbSonic *s, float speed) { s->speed = speed; }

static int grow_out(ZbSonic *s, int need)
{
    if (s->outcap < s->nout + need) {
        int nc = (s->outcap >> 1) + s->outcap + need;
        short *p = (short *)realloc(s->out, (size_t)nc * 2);
        if (!p) return -1;
        s->out = p;
        s->outcap = nc;
    }
    return 0;
}

/* FUN_180085cd0: AMDF over [minp, maxp], unsigned 32-bit products as in the engine.
 * The sum is of unsigned 16-bit differences, so it cannot overflow (maxp <= 246 of them, each below
 * 2^16) and unsigned addition is associative: four accumulators, combined at the end, give the same
 * diff as the single one they replace. That also lets the compiler vectorise the difference loop. */
static unsigned short amdf_diff(short a, short b) { return a < b ? (unsigned short)(b - a) : (unsigned short)(a - b); }

static int period_in_range(const short *x, int minp, int maxp, unsigned *mindiff_o, unsigned *maxdiff_o)
{
    unsigned best = 0, mind = 1, worst = 255, maxd = 0;
    int p, i;
    for (p = minp; p <= maxp; p++) {
        unsigned d0 = 0, d1 = 0, d2 = 0, d3 = 0, diff;
        for (i = 0; i + 4 <= p; i += 4) {
            d0 += amdf_diff(x[i + 0], x[i + p + 0]);
            d1 += amdf_diff(x[i + 1], x[i + p + 1]);
            d2 += amdf_diff(x[i + 2], x[i + p + 2]);
            d3 += amdf_diff(x[i + 3], x[i + p + 3]);
        }
        for (; i < p; i++) d0 += amdf_diff(x[i], x[i + p]);
        diff = (d0 + d1) + (d2 + d3);
        if (!((unsigned)p * mind <= diff * best)) { mind = diff; best = (unsigned)p; }
        if (!(diff * worst <= (unsigned)p * maxd)) { maxd = diff; worst = (unsigned)p; }
    }
    *mindiff_o = mind / best;
    *maxdiff_o = maxd / worst;
    return (int)best;
}

/* FUN_180085b70 with preferNewPeriod = 1 */
static int find_period(ZbSonic *s, const short *x)
{
    int minp = s->minp, maxp = s->maxp, skip = 1, period, ret, i, k;
    unsigned mind, maxd;
    if (4000 < s->rate) skip = s->rate / 4000;
    if (skip == 1) period = period_in_range(x, minp, maxp, &mind, &maxd);
    else {
        int n = s->maxreq / skip;
        for (i = 0; i < n; i++) {
            int acc = 0;
            for (k = 0; k < skip; k++) acc += x[i * skip + k];
            s->down[i] = (short)(acc / skip);
        }
        period = period_in_range(s->down, minp / skip, maxp / skip, &mind, &maxd);
        minp = period * skip - 4 * skip;
        maxp = period * skip + 4 * skip;
        if (minp < s->minp) minp = s->minp;
        if (maxp > s->maxp) maxp = s->maxp;
        period = period_in_range(x, minp, maxp, &mind, &maxd);
    }
    ret = period;
    if (mind != 0 && s->prevperiod != 0) {
        if (!((int)(mind * 3) < (int)maxd || (int)(mind * 2) <= s->prevmindiff * 3)) ret = s->prevperiod;
    }
    s->prevmindiff = (int)mind;
    s->prevperiod = period;
    return ret;
}

/* FUN_180085eb0 */
static void overlap_add(int n, short *out, const short *down, const short *up)
{
    int t;
    for (t = 0; t < n; t++) out[t] = (short)((down[t] * (n - t) + up[t] * t) / n);
}

static int copy_input(ZbSonic *s, const short *x, int n)
{
    if (n <= 0) return 1;
    if (grow_out(s, n) < 0) return 0;
    if (!s->out) return 0;
    memcpy(s->out + s->nout, x, (size_t)n * 2);
    s->nout += n;
    return 1;
}

/* FUN_1800856e0 */
static int change_speed(ZbSonic *s, float speed)
{
    int numin = s->nin, pos = 0, ns;
    if (numin < s->maxreq) return 0;
    do {
        const short *x = s->in + pos;
        if (s->remain < 1) {
            int period = find_period(s, x);
            float fp = (float)period;
            if (speed <= 1.0f) {
                ns = period;
                if (0.5f <= speed) s->remain = (int)((((speed + speed) - 1.0f) * fp) / (1.0f - speed));
                else ns = (int)((fp * speed) / (1.0f - speed));
                if (grow_out(s, ns + period) < 0) return -1;
                memcpy(s->out + s->nout, x, (size_t)period * 2);
                overlap_add(ns, s->out + s->nout + period, x + period, x);
                s->nout += ns + period;
                pos += ns;
            } else {
                ns = period;
                if (speed < 2.0f) s->remain = (int)(((2.0f - speed) * fp) / (speed - 1.0f));
                else ns = (int)(fp / (speed - 1.0f));
                if (grow_out(s, ns) < 0) return -1;
                overlap_add(ns, s->out + s->nout, x, x + period);
                s->nout += ns;
                pos += period + ns;
            }
        } else {
            ns = s->remain < s->maxreq ? s->remain : s->maxreq;
            if (!copy_input(s, x, ns)) return -1;
            s->remain -= ns;
            pos += ns;
        }
        if (ns == 0) return 0;
    } while (pos + s->maxreq <= numin);
    ns = s->nin - pos;
    if (ns > 0) memmove(s->in, s->in + pos, (size_t)ns * 2);
    s->nin = ns;
    return 0;
}

/* FUN_180085f60 (pitch = rate = volume = 1) */
static int process(ZbSonic *s)
{
    float sp = s->speed / 1.0f;
    if (1.00001 < (double)sp || (double)sp < 0.99999) return change_speed(s, sp);
    else { if (!copy_input(s, s->in, s->nin)) return -1; s->nin = 0; }
    return 0;
}

int zb_sonic_write(ZbSonic *s, const short *x, int n)
{
    if (!s || n < 0 || (n && !x)) return -1;
    if (n) {
        if (s->incap < s->nin + n) {
            int nc = (s->incap >> 1) + s->incap + n;
            short *p = (short *)realloc(s->in, (size_t)nc * 2);
            if (!p) return -1;
            s->in = p;
            s->incap = nc;
        }
        memcpy(s->in + s->nin, x, (size_t)n * 2);
        s->nin += n;
    }
    return process(s);
}

/* FUN_180086200 */
int zb_sonic_flush(ZbSonic *s)
{
    int remaining, pad, expected;
    if (!s) return -1;
    remaining = s->nin; pad = s->maxreq * 2;
    expected = (int)(((float)remaining / (s->speed / 1.0f) + (float)0) / (1.0f * 1.0f) + 0.5f) + s->nout;
    if (s->incap < remaining + pad + remaining) {
        int nc = (s->incap >> 1) + s->incap + pad + remaining;
        short *p = (short *)realloc(s->in, (size_t)nc * 2);
        if (!p) return -1;
        s->in = p;
        s->incap = nc;
    }
    memset(s->in + remaining, 0, (size_t)pad * 2);
    s->nin += pad;
    if (process(s) < 0) return -1;
    if (expected < s->nout) s->nout = expected;
    s->nin = 0;
    s->remain = 0;
    return 0;
}

int zb_sonic_available(const ZbSonic *s) { return s->nout; }

int zb_sonic_read(ZbSonic *s, short *dst, int max)
{
    int n;
    if (!s || !dst || max <= 0) return 0;
    n = s->nout < max ? s->nout : max;
    if (n <= 0) return 0;
    memcpy(dst, s->out, (size_t)n * 2);
    if (s->nout - n > 0) memmove(s->out, s->out + n, (size_t)(s->nout - n) * 2);
    s->nout -= n;
    return n;
}
