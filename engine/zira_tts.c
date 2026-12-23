/* Microsoft David / Zira / Mark text to speech: library interface (see zira_tts.h).
 *
 * The pipeline is the same one zira_say.c drives: zf1 (text -> sentences with pronunciations) -> zf2 (prosody,
 * phone tree, feature matrix, SAPI events) -> zb (acoustics, 16 kHz PCM).  This file adds what a host needs:
 * streaming in small chunks, SAPI-style events with UTF-8 byte offsets into the text it was given, a cancel flag
 * another thread may set, and the voice's emotion recipes.
 */
#include "zira_tts.h"

#include "zb.h"
#include "zb_atomic.h"
#include "zf.h"
#include "zf2.h"
#include "eva_voice.h"   /* the neural voices (Eva, Sarah, Matilda) */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define DEF_DIR "C:/Windows/Speech_OneCore/Engines/TTS/en-US"
#define CHUNK 1600              /* 100 ms: the granularity of streaming and of zira_tts_cancel */

struct zira_tts {
    char dir[1024];
    char voice[32];
    char emotion[32];
    ZbVoice *vb;                /* the selected voice */
    zf2_voice *vf;
    ZbVoice *db;                /* David, loaded on demand for <lang> (see below) */
    zf2_voice *df;
    zf1_engine *e;
    int male;                   /* the voice's gender decides whether <lang> switches to David */
    int lcid;                   /* locale, which the neural voices' networks need (1033, 2057, 3081) */
    EvaModel *eva;              /* the neural back end, when the voice is one of those three */
    ZbSapi sapi;                /* engine-site rate/volume (the emotion is filled in per voice at speak time) */
    int rate_ext;               /* fast extension: extra per-phone <rate> steps above site rate 10 */
    int pitch;                  /* offset added to every phone's <pitch middle> */
    volatile int cancel;
};

static int stricmp_ascii(const char *a, const char *b)
{
    for (; *a && *b; a++, b++) {
        int x = *a >= 'A' && *a <= 'Z' ? *a + 32 : *a, y = *b >= 'A' && *b <= 'Z' ? *b + 32 : *b;
        if (x != y) return x - y;
    }
    return *a - *b;
}

const char *zira_tts_voice(const zira_tts *t) { return t ? t->voice : NULL; }

/* The neural voices are the ones whose APM has only duration models; Eva, Sarah and Matilda are the three
 * whose .NNM/.TDAT the Sapple bundle carries.  The locale feeds NN.NumericLinguisticFeatureNormFactor and the
 * lower-case file names Windows ships. */
static int voice_lcid(const char *voice)
{
    if (!stricmp_ascii(voice, "Sarah")) return 2057;
    if (!stricmp_ascii(voice, "Matilda")) return 3081;
    return 1033;
}

static int is_neural(const char *voice)
{
    return !stricmp_ascii(voice, "Eva") || !stricmp_ascii(voice, "Sarah") || !stricmp_ascii(voice, "Matilda");
}

zira_tts *zira_tts_open(const char *data_dir, const char *voice, char *err, size_t errlen)
{
    zira_tts *t = (zira_tts *)calloc(1, sizeof *t);
    char vpath[1200], dat[1200];
    static const char *const known[3] = {"David", "Zira", "Mark"};
    int i;
    if (!t) {
        if (err) snprintf(err, errlen, "out of memory");
        return NULL;
    }
    snprintf(t->dir, sizeof t->dir, "%s", data_dir && *data_dir ? data_dir : DEF_DIR);
    snprintf(t->voice, sizeof t->voice, "%s", voice && *voice ? voice : "David");
    for (i = 0; i < 3; i++)
        if (!stricmp_ascii(t->voice, known[i])) snprintf(t->voice, sizeof t->voice, "%s", known[i]);
    t->male = stricmp_ascii(t->voice, "Zira") != 0;
    t->sapi.volume = 100;
    snprintf(vpath, sizeof vpath, "%s/M1033%s", t->dir, t->voice);
    snprintf(dat, sizeof dat, "%s/MSTTSLocEnUS.dat", t->dir);
    t->vb = zb_voice_load(vpath, err, (int)errlen);
    if (!t->vb) goto fail;
    t->vf = zf2_voice_load(vpath);
    t->e = zf1_open(dat);
    if (!t->vf || !t->e) {
        if (err) snprintf(err, errlen, "cannot load %s.INI or %s", vpath, dat);
        goto fail;
    }
    /* The voice's models were trained on Microsoft's own phone numbering, which for the en-GB/en-AU voices is
     * not the en-US one the frontend speaks; translate it so every phone is asked about the model that was
     * trained for it. */
    zf2_voice_set_phone_set(t->vf, zb_voice_phone_set(t->vb));
    t->lcid = voice_lcid(t->voice);
    if (is_neural(t->voice)) {
        char e2[256];
        t->eva = eva_model_open(vpath, t->lcid, t->vf, e2, sizeof e2);
        if (!t->eva) {
            if (err) snprintf(err, errlen, "%s", e2);
            goto fail;
        }
    } else if (!zb_voice_has_acoustics(t->vb)) {
        if (err) snprintf(err, errlen, "%s.APM lacks LSF/LF0 models", vpath);
        goto fail;
    }
    return t;
fail:
    zira_tts_close(t);
    return NULL;
}

void zira_tts_close(zira_tts *t)
{
    if (!t) return;
    if (t->eva) eva_model_close(t->eva);
    if (t->e) zf1_close(t->e);
    if (t->vf) zf2_voice_free(t->vf);
    if (t->vb) zb_voice_free(t->vb);
    if (t->df) zf2_voice_free(t->df);
    if (t->db) zb_voice_free(t->db);
    free(t);
}

/* -10..10 is the engine's engine-site rate.  Above that we keep the site at 10 (where the engine clamps) and put
 * the remainder on every phone's SAPI <rate>, which multiplies by the same 3^(n/10); 20 is then 9x normal. */
void zira_tts_set_rate(zira_tts *t, int rate)
{
    if (rate < -10) rate = -10;
    if (rate > 20) rate = 20;
    t->sapi.rate = rate > 10 ? 10 : rate;
    t->rate_ext = rate > 10 ? rate - 10 : 0;
}

void zira_tts_set_volume(zira_tts *t, int volume) { t->sapi.volume = volume < 0 ? 0 : volume > 100 ? 100 : volume; }
void zira_tts_set_pitch(zira_tts *t, int pitch) { t->pitch = pitch < -10 ? -10 : pitch > 10 ? 10 : pitch; }
void zira_tts_cancel(zira_tts *t) { zb_cancel_store(&t->cancel, 1); }

int zira_tts_set_emotion(zira_tts *t, const char *name)
{
    ZbStyle st;
    if (name && *name && zb_emotion(t->vb, name, &st)) return -1;
    snprintf(t->emotion, sizeof t->emotion, "%s", name ? name : "");
    return 0;
}

const char *zira_tts_emotion_name(const zira_tts *t, int i) { return zb_emotion_name(t->vb, i); }

/* zf1 reports text positions as UTF-16 code units of the string handed to zf1_speak_utf8; map them back to UTF-8
 * byte offsets the same way zf_from_utf8 decodes (a bad byte is one unit). */
static long *utf16_to_utf8_map(const char *s, long *nunits)
{
    size_t len = strlen(s), i = 0;
    long *m = (long *)malloc(sizeof(long) * (2 * len + 2)), n = 0;
    if (!m) return NULL;
    while (i < len) {
        unsigned c = (unsigned char)s[i], cp = c;
        int extra = c >= 0xf0 ? 3 : c >= 0xe0 ? 2 : c >= 0xc0 ? 1 : 0, ok = 0, k;
        if (extra) {
            ok = 1;
            cp = c & (extra == 3 ? 7u : extra == 2 ? 15u : 31u);
            for (k = 1; k <= extra; k++) {
                unsigned d = i + (size_t)k < len ? (unsigned char)s[i + (size_t)k] : 0;
                if ((d & 0xc0) != 0x80) ok = 0;
                else cp = (cp << 6) | (d & 0x3f);
            }
        }
        m[n++] = (long)i;
        if (ok) {
            if (cp > 0xffff) m[n++] = (long)i;   /* a surrogate pair is two UTF-16 units */
            i += (size_t)extra + 1;
        } else {
            i++;
        }
    }
    m[n] = (long)len;
    *nunits = n;
    return m;
}

typedef struct {
    zira_tts *t;
    const zira_callbacks *cb;
    uint64_t base;              /* samples handed to the host so far */
    const long *map;            /* UTF-16 unit -> UTF-8 byte, within the current piece */
    long nmap, tbase;           /* tbase = byte offset of the piece in the whole text */
    const zf2_events *ev;       /* events of the sentence being synthesized */
    const ZbTrace *tr;
    int stopped;
    char name[512];
} speak_ctx;

static long map_pos(const speak_ctx *c, long u)
{
    if (u < 0) u = 0;
    if (u > c->nmap) u = c->nmap;
    return c->tbase + c->map[u];
}

static void emit(speak_ctx *c, int type, long upos, long ulen, const char *name)
{
    zira_event e;
    if (!c->cb->event) return;
    e.type = type;
    e.audio_pos = c->base;
    e.text_pos = map_pos(c, upos);
    e.text_len = map_pos(c, upos + ulen) - e.text_pos;
    e.name = name;
    c->cb->event(&e, c->cb->user);
}

static void utf8_of(char *out, size_t outlen, const uint16_t *w)
{
    size_t o = 0;
    int i;
    for (i = 0; w && w[i] && o + 4 < outlen; i++) {
        unsigned u = w[i];
        if (u < 0x80) out[o++] = (char)u;
        else if (u < 0x800) { out[o++] = (char)(0xc0 | u >> 6); out[o++] = (char)(0x80 | (u & 63)); }
        else { out[o++] = (char)(0xe0 | u >> 12); out[o++] = (char)(0x80 | (u >> 6 & 63)); out[o++] = (char)(0x80 | (u & 63)); }
    }
    out[o] = 0;
}

/* hand [pcm, pcm+n) to the host in CHUNK-sample pieces, checking the cancel flag between them */
static void deliver(speak_ctx *c, const short *pcm, long n)
{
    long i;
    for (i = 0; i < n && !c->stopped; ) {
        long k = n - i < CHUNK ? n - i : CHUNK;
        if (zb_cancel_load(&c->t->cancel)) { c->stopped = 1; break; }
        if (c->cb->audio && c->cb->audio(pcm + i, (size_t)k, c->cb->user)) {
            c->stopped = 1;
            zb_cancel_store(&c->t->cancel, 1);
        }
        i += k;
        c->base += (uint64_t)k;
    }
}

/* zb_synth streams PCM: the float path hands over one synthesis block per call (tr->block_phone0 says which
 * phones it covers), the int path the whole utterance.  Events are placed at their phone's share of the
 * frames in the buffer that carries them, which is what the wave stage's own redistribution does too. */
static int sink(void *user, const short *pcm, int n)
{
    speak_ctx *c = (speak_ctx *)user;
    const ZbTrace *tr = c->tr;
    long *cum = NULL, done = 0;
    int i, p, s, p0 = 0, pn = 0, p1 = 0;
    if (!c->cb->event) {
        deliver(c, pcm, n);
        return c->stopped;
    }
    if (tr) {
        p0 = tr->block_phone0;
        pn = tr->block_phones > 0 ? tr->block_phones : tr->nphone - p0;
        if (pn < 0) pn = 0;
        p1 = p0 + pn;
    }
    if (tr && tr->dur && tr->nframe > 0 && pn > 0 && (cum = (long *)malloc(sizeof(long) * ((size_t)pn + 1))) != NULL) {
        long f = 0;
        for (p = p0; p < p1; p++) {
            cum[p - p0] = f;
            for (s = 0; s < tr->nstate; s++) f += tr->dur[p * tr->nstate + s];
        }
        cum[pn] = f;
    }
    for (i = 0; c->ev && i < c->ev->n && !c->stopped; i++) {
        const zf2_event *e = &c->ev->ev[i];
        long at;
        if (e->id != ZF2_EV_WORD && e->id != ZF2_EV_SENTENCE && e->id != ZF2_EV_BOOKMARK) continue;
        /* an event for a phone of an earlier block already went out with that block; one for a later block
         * waits for it (events are in phone order) */
        if (e->phone >= 0 && e->phone < p0) continue;
        if (e->phone < 0 && p0 > 0) continue;
        if (e->phone >= p1) break;
        at = 0;
        if (cum && e->phone > 0 && cum[pn] > 0)
            at = (long)((double)n * (double)cum[e->phone - p0] / (double)cum[pn] + 0.5);
        if (at > n) at = n;
        if (at > done) { deliver(c, pcm + done, at - done); done = at; }
        if (c->stopped) break;
        if (e->id == ZF2_EV_BOOKMARK) {
            utf8_of(c->name, sizeof c->name, e->str);
            emit(c, ZIRA_EV_BOOKMARK, (long)e->lparam, 0, c->name);
        } else {
            emit(c, e->id == ZF2_EV_WORD ? ZIRA_EV_WORD : ZIRA_EV_SENTENCE, (long)e->lparam, (long)e->wparam, NULL);
        }
    }
    if (!c->stopped && done < n) deliver(c, pcm + done, n - done);
    free(cum);
    return c->stopped;
}

/* set_rate's fast extension and set_pitch, applied the way SAPI's <rate>/<pitch middle> would be */
static void apply_controls(const zira_tts *t, ZbUtt *u)
{
    int p;
    if (!t->rate_ext && !t->pitch) return;
    for (p = 0; p < u->nphone; p++) {
        int r = u->ph[p].c.rate + t->rate_ext, pi = u->ph[p].c.pitch + t->pitch;
        u->ph[p].c.rate = r < -20 ? -20 : r > 20 ? 20 : r;
        u->ph[p].c.pitch = pi < -10 ? -10 : pi > 10 ? 10 : pi;
    }
}

/* one piece of the text, with one voice */
static int speak_piece(zira_tts *t, speak_ctx *c, const char *piece, int xml, ZbVoice *vb, zf2_voice *vf)
{
    zf_sentence s;
    int rc = 0, next;
    long nmap = 0;
    long *map = c->cb->event ? utf16_to_utf8_map(piece, &nmap) : NULL;
    if (c->cb->event && !map) return -1;
    c->map = map;
    c->nmap = nmap;
    if (zb_emotion(vb, t->emotion, &t->sapi.style)) memset(&t->sapi.style, 0, sizeof t->sapi.style);
    if (zf1_speak_utf8(t->e, piece, xml) < 0) rc = -1;
    while (!rc && !zb_cancel_load(&t->cancel) && !c->stopped) {
        ZbUtt u;
        zf2_events ev;
        ZbTrace tr;
        next = zf1_next_sentence(t->e, &s);
        if (next != 1) {
            if (next < 0) rc = -1;
            break;
        }
        memset(&u, 0, sizeof u);
        memset(&ev, 0, sizeof ev);
        memset(&tr, 0, sizeof tr);
        if (t->eva && vb == t->vb) {
            /* Neural voices: zf2_process's steps, but keeping the sentence tree, which the network's
             * linguistic features and the prosody models are read from. */
            zf2_sent *zs = zf2_run(vf, &s);
            int ok = zs != NULL;
            if (!zs) rc = -1;
            else if (zf2_features(zs, &u) != 0) { rc = -1; ok = 0; }
            else if (c->cb->event && zf2_make_events(zs, &ev) != 0) { rc = -1; ok = 0; }
            if (ok && u.nphone > 0) {
                apply_controls(t, &u);
                c->ev = c->cb->event ? &ev : NULL;
                c->tr = c->cb->event ? &tr : NULL;
                int synth_rc = eva_synth(t->eva, vb, zs, &u, &t->sapi, sink, c, c->cb->event ? &tr : NULL);
                if (synth_rc && !c->stopped && !zb_cancel_load(&t->cancel)) rc = -1;
                c->ev = NULL;
                c->tr = NULL;
                zb_trace_free(&tr);
            }
            if (zs) zf2_sent_free(zs);
        } else if (zf2_process(vf, &s, &u, c->cb->event ? &ev : NULL) != 0) {
            rc = -1;
        } else if (u.nphone > 0) {
            apply_controls(t, &u);
            c->ev = c->cb->event ? &ev : NULL;
            c->tr = c->cb->event ? &tr : NULL;
            int synth_rc = zb_synth_cancelable(vb, &u, &t->sapi, sink, c,
                                               c->cb->event ? &tr : NULL, &t->cancel);
            if (synth_rc && !c->stopped && !zb_cancel_load(&t->cancel)) rc = -1;
            c->ev = NULL;
            c->tr = NULL;
            zb_trace_free(&tr);
        }
        zf2_events_free(&ev);
        zf2_utt_free(&u);
        zf_sentence_free(&s);
    }
    c->map = NULL;
    free(map);
    return rc;
}

int zira_tts_speak_checked(zira_tts *t, const char *utf8, int flags, const zira_callbacks *cb,
                           int (*check_cancel)(void *), void *check_user)
{
    speak_ctx c;
    zira_callbacks none;
    char *work, *p;
    int xml = (flags & ZIRA_SPEAK_XML) != 0, rc = 0;
    if (!t || !utf8) return -1;
    if (!cb) {
        memset(&none, 0, sizeof none);
        cb = &none;
    }
    memset(&c, 0, sizeof c);
    c.t = t;
    c.cb = cb;
    zb_cancel_store(&t->cancel, 0);
    if (check_cancel && check_cancel(check_user)) {
        zb_cancel_store(&t->cancel, 1);
        return 1;
    }
    if (!xml || !t->male) {
        if (*utf8 && !zb_cancel_load(&t->cancel))
            rc = speak_piece(t, &c, utf8, xml, t->vb, t->vf);
        goto done;
    }
    work = (char *)malloc(strlen(utf8) + 1);
    if (!work) return -1;
    strcpy(work, utf8);
    p = work;
    /* SAPI hands <lang langid="..."> ... </lang> to the language's default voice as a separate job, keeping the
       gender: a male voice switches to David, Zira (female) stays herself.  Same rule as zira_say.c. */
    while (*p && !rc && !zb_cancel_load(&t->cancel) && !c.stopped) {
        char *tag = xml && t->male ? strstr(p, "<lang") : NULL, *piece = p, *end = NULL;
        int david = 0;
        if (tag == p) {
            char *gt = strchr(p, '>'), *close = gt ? strstr(gt, "</lang>") : NULL;
            if (gt && close) {
                *close = 0;
                piece = gt + 1;
                end = close + 7;
                david = 1;
            } else tag = NULL;
        }
        if (!david) {
            if (tag) { *tag = 0; end = tag; }
            else end = p + strlen(p);
        }
        if (david && (!t->db || !t->df)) {
            char dp[1200], err[256];
            snprintf(dp, sizeof dp, "%s/M1033David", t->dir);
            t->db = zb_voice_load(dp, err, sizeof err);
            t->df = zf2_voice_load(dp);
            if (!t->db || !t->df) { zb_voice_free(t->db); zf2_voice_free(t->df); t->db = NULL; t->df = NULL; }
        }
        if (*piece) {
            ZbVoice *ub = david && t->db && t->df ? t->db : t->vb;
            zf2_voice *uf = david && t->db && t->df ? t->df : t->vf;
            c.tbase = (long)(piece - work);
            rc = speak_piece(t, &c, piece, xml, ub, uf);
        }
        if (end == tag && tag) { *tag = '<'; p = tag; }   /* restore the '<' we cut at */
        else p = end;
    }
    free(work);
done:
    if (rc == 0 && (zb_cancel_load(&t->cancel) || c.stopped)) rc = 1;
    if (rc == 0 && cb->event) {
        zira_event e;
        memset(&e, 0, sizeof e);
        e.type = ZIRA_EV_END;
        e.audio_pos = c.base;
        e.text_pos = (long)strlen(utf8);
        cb->event(&e, cb->user);
    }
    return rc;
}

int zira_tts_speak(zira_tts *t, const char *utf8, int flags, const zira_callbacks *cb)
{
    return zira_tts_speak_checked(t, utf8, flags, cb, NULL, NULL);
}
