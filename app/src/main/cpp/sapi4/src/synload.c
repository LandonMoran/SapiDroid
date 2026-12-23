// Voice loading for the synthesizer: the voice file's Inventory stream (codebooks, unit blobs, the
// derived FFT and noise tables), the synthesizer's set-up and the mode characters.
#include "voice.h"
#include "effect.h"
#include "fe_input.h"
#include "crt_vc.h"
#include "x87.h"
#include <math.h>
#include <string.h>

LAYOUT(VocVoice, _40, 0x40);
LAYOUT(ModeTable, inv, 0x20);
#ifdef DECOMP_HOOK
_Static_assert(sizeof(VocVoice) == 0x44, "VocVoice");
#endif

float voc_gauss(int32_t *have, float *a, float *b) {
    if (*have == 1) {
        *have = 0;
        return *b;
    }
    double u1 = (double)vc_rand() * 3.0517578125e-05;
    double u2 = (double)vc_rand() * 3.0517578125e-05;
    double r = sqrt(log(1.0 - u1) * -2.0);
    double t = u2 * 6.283185307179586;
    *a = (float)(cos(t) * r);
    *b = (float)(sin(t) * r);
    *have = 1;
    return *a;
}

int8_t *voc_noise_make(int32_t n) {
    int32_t have = 0;
    float a, b;
    int8_t *p = vc_malloc((size_t)(uint32_t)n);
    if (!p) return NULL;
    for (int32_t i = 0; i < n; i++) {
        double v = (double)voc_gauss(&have, &a, &b) * 50.0;
        v = x87_jbe(v, 0.0) ? v - 0.5 : v + 0.5;
        p[i] = (int8_t)x87_ftol(v);
    }
    return p;
}

void voc_sine_table(int32_t n, float *out) {
    double step = 3.141592653589793 / (double)n;
    int32_t half = n / 2;
    out[0] = 0.0f;
    out[n] = 0.0f;
    for (int32_t i = 1; i < half; i++) {
        double s = sin((double)i * step);
        out[i] = (float)s;
        out[n - i] = (float)s;
        out[n + i] = (float)-s;
        out[2 * n - i] = (float)-s;
    }
    out[half] = 1.0f;
    out[(3 * n) / 2] = -1.0f;
}

float *voc_fade_window(int32_t n) {
    float *w = vc_malloc((size_t)(uint32_t)n * 4);
    if (!w) return NULL;
    double step = 3.141592653589793 / (double)n;
    for (int32_t i = 0; i < n; i++) w[i] = (float)((cos((double)i * step) + 1.0) * 0.5);
    return w;
}

VocVoice *voc_header_load(void *stm) {
    VocVoice *v;
    uint32_t got = 0;
    float *sine;
    if (!stm) return NULL;
    v = vc_malloc(sizeof(VocVoice));
    if (!v) return NULL;
    memset(v, 0, sizeof(VocVoice));
    if (vc_stm_read(stm, &v->noise_len, 4, &got) < 0 || got != 4 ||
        v->noise_len <= 0 || v->noise_len > 1000000) goto bad;
    GPSET(v->noise, voc_noise_make(v->noise_len));
    if (!v->noise) goto bad;
    v->_40 = 0;
    if (vc_stm_read(stm, &v->order, 4, &got) < 0 || got != 4) goto bad;
    if (vc_stm_read(stm, &v->n_lsf, 4, &got) < 0 || got != 4) goto bad;
    if (vc_stm_read(stm, &v->n_exc, 4, &got) < 0 || got != 4) goto bad;
    if (vc_stm_read(stm, &v->n_dexc, 4, &got) < 0 || got != 4) goto bad;
    if (vc_stm_read(stm, &v->fft_n, 4, &got) < 0 || got != 4) goto bad;
    if (vc_stm_read(stm, &v->fft_log2, 4, &got) < 0 || got != 4) goto bad;
    if (v->order <= 0 || v->order > 30 || v->n_lsf < 0 || v->n_lsf > 64 ||
        v->n_exc < 0 || v->n_exc > 64 || v->n_dexc < 0 || v->n_dexc > 64 ||
        v->fft_n <= 0 || v->fft_n > 512 || v->fft_log2 < 0 || v->fft_log2 > 9 ||
        (1 << v->fft_log2) != v->fft_n) goto bad;
    sine = vc_malloc((size_t)(uint32_t)v->fft_n * 8);
    GPSET(v->sine, sine);
    if (!sine) goto bad;
    voc_sine_table(v->fft_n, sine);
    GPSET(v->window, voc_fade_window(v->fft_n));
    if (!v->window) goto bad;
    return v;
bad:
    vc_free(GP(void, v->sine));
    vc_free(GP(void, v->window));
    vc_free(GP(void, v->noise));
    vc_free(v);
    return NULL;
}

Codebook *voc_codebook_load(void *stm) {
    Codebook *cb;
    uint32_t got = 0;
    uint64_t bytes64;
    uint32_t bytes;
    float *d;
    if (!stm) return NULL;
    cb = vc_malloc(sizeof(Codebook));
    if (!cb) return NULL;
    memset(cb, 0, sizeof *cb);
    if (vc_stm_read(stm, &cb->count, 4, &got) < 0 || got != 4) goto bad;
    if (vc_stm_read(stm, &cb->dim, 4, &got) < 0 || got != 4) goto bad;
    if (cb->count <= 0 || cb->dim <= 0 || cb->count > 65536 || cb->dim > 4096) goto bad;
    bytes64 = (uint64_t)(uint32_t)cb->count * (uint64_t)(uint32_t)cb->dim * 4u;
    if (bytes64 == 0 || bytes64 > 64u * 1024u * 1024u) goto bad;
    bytes = (uint32_t)bytes64;
    d = vc_malloc(bytes);
    GPSET(cb->data, d);
    if (!d) goto bad;
    if (vc_stm_read(stm, d, bytes, &got) < 0 || got != bytes) goto bad;
    return cb;
bad:
    vc_free(GP(void, cb->data));
    vc_free(cb);
    return NULL;
}

static int load_books(void *stm, int32_t n, GPTR(GPTR(const Codebook)) *out) {
    if (!n) return 1;
    if (n < 0 || n > 64) return 0;
    GPTR(const Codebook) *a = vc_calloc((size_t)(uint32_t)n, sizeof(GPTR(const Codebook)));
    GPSET(*out, a);
    if (!a) return 0;
    for (int32_t i = 0; i < n; i++) {
        GPSET(a[i], voc_codebook_load(stm));
        if (!a[i]) return 0;
    }
    return 1;
}

static void free_books(GPTR(GPTR(const Codebook)) arr, int32_t n) {
    if (!arr) return;
    GPTR(const Codebook) *a = GP(GPTR(const Codebook), arr);
    if (a && n > 0) {
        for (int32_t i = 0; i < n; i++) {
            const Codebook *cb = GP(const Codebook, a[i]);
            if (!cb) continue;
            if (cb->data) vc_free(GP(void, cb->data));
            vc_free(GP(void, a[i]));
        }
    }
    vc_free(GP(void, arr));
}

static void voc_inventory_free(VocVoice *v) {
    if (!v) return;
    free_books(v->lsf, v->n_lsf);
    free_books(v->exc, v->n_exc);
    free_books(v->dexc, v->n_dexc);
    if (v->sine) vc_free(GP(void, v->sine));
    if (v->window) vc_free(GP(void, v->window));
    if (v->noise) vc_free(GP(void, v->noise));
    vc_free(v);
}

VocVoice *voc_inventory_load(void *stm) {
    VocVoice *v = voc_header_load(stm);
    if (!v) return NULL;
    v->_00 = 0;
    if (!load_books(stm, v->n_lsf, &v->lsf)) goto bad;
    if (!load_books(stm, v->n_exc, &v->exc)) goto bad;
    if (!load_books(stm, v->n_dexc, &v->dexc)) goto bad;
    uint32_t got = 0, size = 0;
    if (vc_stm_read(stm, &v->_20, 4, &got) < 0 || got != 4) goto bad;
    if (vc_stm_read(stm, &size, 4, &got) < 0 || got != 4) goto bad;
    if (v->_20 < 0 || v->_20 > 100000 || size == 0 || size > 128u * 1024u * 1024u) goto bad;
    if ((uint64_t)(uint32_t)v->_20 * 4u + 4u > size) goto bad;
    uint8_t *blob = vc_malloc(size);
    if (!blob) goto bad;
    if (vc_stm_read(stm, blob, size, &got) < 0 || got != size) { vc_free(blob); goto bad; }
    // count + 1 offsets, relative to the end of the offset table, become pointers
    uint32_t base_off = (uint32_t)v->_20 * 4u + 4u;
    uint8_t *base = blob + base_off;
#ifdef DECOMP_HOOK
    GPSET(v->units, (GPTR(const uint8_t) *)(void *)blob);
    for (int32_t i = 0; i <= v->_20; i++) ((uint32_t *)(void *)blob)[i] += GHOST(base);
#else
    // (a portable build keeps the offsets and makes a separate table of host pointers)
    const uint8_t **u = vc_malloc(((size_t)(uint32_t)v->_20 + 1) * sizeof(*u));
    if (!u) { vc_free(blob); goto bad; }
    for (int32_t i = 0; i <= v->_20; i++) {
        uint32_t off;
        memcpy(&off, blob + (size_t)i * 4u, 4);
        if (off > size - base_off) { vc_free(u); vc_free(blob); goto bad; }
        u[i] = base + off;
    }
    v->units = u;
#endif
    return v;
bad:
    voc_inventory_free(v);
    return NULL;
}

int32_t voc_setup(VocSynthState *s, const VocVoice *v, int32_t unused) {
    (void)unused;
    if (!s || !v || v->order <= 0 || v->order > 30) return 0;
    GPSET(s->voice, v);
    s->rate = (float)v->noise_len;
    s->order = v->order;
    float *mem = vc_malloc((size_t)(uint32_t)s->order * 4 + 4);
    GPSET(s->mem, mem);
    float *last = vc_calloc((size_t)(uint32_t)(s->order + 1), 4);
    GPSET(s->last_lpc, last);
    if (!mem || !last) return 0;
    memset(mem, 0, (size_t)(uint32_t)s->order * 4 + 4);
    s->out = 0;
    s->cap = 0;
    s->unit = 0;
    s->flags = 0;
    s->noise_pos = 0;
    return 1;
}

static ModeTable *mode_table(int32_t mode) {
    return GP(ModeTable, GP(GPTR(ModeTable), *DLLPTR(GPTR(ModeTable), 0x63738bc0))[mode]);
}

int32_t voc_engine_init(VocEngine *v, uint8_t *qin, uint8_t *qout, int32_t mode, int32_t style, void *stg,
                        int32_t pcm16, uint32_t rate, uint32_t rate_out, int32_t no_load, uint32_t hwnd,
                        uint32_t msg) {
    GPSET(v->in, (struct Queue *)(void *)qin);
    GPSET(v->out, (struct Queue *)(void *)qout);
    v->hwnd = hwnd;
    v->pcm16 = pcm16;
    v->msg = msg;
    v->rate = rate;
    v->chunks = 0;
    v->rate_out = rate_out;
    void *stm = NULL;
    uint8_t *hdr;
    uint32_t got = 0;
    if (vc_stg_open_stream(stg, DLLVAR(const uint16_t, 0x6371ef30), &stm) < 0 || !stm) return (int32_t)0x80004005;
    hdr = vc_malloc(0x8f8);
    if (hdr) {
        if (vc_stm_read(stm, hdr, 0x8f8, &got) < 0 || got != 0x8f8) { vc_free(hdr); vc_com_release(stm); return (int32_t)0x80004005; }
        vc_free(hdr);
    }
    vc_com_release(stm);
    if (vc_stg_open_stream(stg, DLLVAR(const uint16_t, 0x6371f594), &stm) < 0 || !stm)
        return (int32_t)0x80004005;
    v->mode = mode;
    v->style = style;
    void *cs = DLLVAR(void, 0x63738ba8);
    vc_EnterCriticalSection(cs);
    ModeTable *mt = mode_table(mode);
    if (!mt->loaded) {
        if (no_load) return (int32_t)0x80004005;     // (the lock stays held and the stream open)
        VocVoice *inv = voc_inventory_load(stm);
        if (!inv) {
            vc_LeaveCriticalSection(cs);
            vc_com_release(stm);
            return (int32_t)0x80004005;
        }
        GPSET(mt->inv, inv);
        mode_table(mode)->loaded = 1;
    }
    vc_LeaveCriticalSection(cs);
    vc_com_release(stm);
    if (rate == 0x5622 && rate_out == 0x1f40) v->resample[0] = voc_resampler_new(0);
    else if (rate == 0x2b11 && rate_out == 0x1f40) v->resample[2] = voc_resampler_new(2);
    else if (rate == 0x1f40 && rate_out == 0x2b11) v->resample[3] = voc_resampler_new(3);
    else if (rate == 0x5622 && rate_out == 0x3e80) v->resample[1] = voc_resampler_new(1);
    if (!voc_setup(&v->st, GP(const VocVoice, mode_table(mode)->inv), no_load)) return (int32_t)0x80004005;
    if (style < 0) voc_init(v, -style);
    return 1;
}

void voc_init(VocEngine *v, int32_t style) {
    VocSynthState *s = &v->st;
    if (style == 0) {
        s->flags = 0;
        s->forder = 0;
        if (s->mem) {           // (sic: the filter state is freed when the LPC memory exists)
            vc_free(GP(void, s->fmem));
            s->fmem = 0;
        }
        s->fcoef = 0;
        Effect *ef = GP(Effect, s->effect);
        if (ef) ef->ncoef = 0;
        return;
    }
    ModeTable *mt = mode_table(v->mode);
    const uint8_t *d;
    uint32_t n;
    if (!mt || !mt->modes || style <= 0 || style > mt->count) return;
    d = GP(const uint8_t, GP(GPTR(const uint8_t), mt->modes)[style]);
    if (!d) return;
    n = voice_rec_count(d);
    for (uint32_t i = 0; i < n; i++) {
        int32_t key, len, arg;
        const uint8_t *rec = voice_rec(d, i, &key, &len);
        switch (key & 0xffffff) {
        case 1:
            s->flags |= 1;
            break;
        case 2:
        case 3:
            s->flags = (key & 0xffffff) == 2 ? (s->flags & ~4u) | 2 : (s->flags & ~2u) | 4;
            if (len < 4) break;
            memcpy(&arg, rec, 4);
            if (arg < 0 || arg > 10000) break;
            {
                size_t bytes = (size_t)(uint32_t)arg * 4u + 4u;
                float *m = vc_realloc(GP(void, s->fmem), bytes);
                if (!m) break;
                GPSET(s->fmem, m);
                GPSET(s->fcoef, (const float *)(const void *)(rec + 4));
                s->forder = arg;
                memset(m, 0, bytes);
            }
            break;
        case 4:
            if (len < 4) break;
            memcpy(&arg, rec, 4);
            if (arg < 1 || arg > 7) break;
            if (!s->effect) {
                Effect *ef = vc_malloc(sizeof(Effect));
                if (ef) ef = effect_ctor(ef);
                GPSET(s->effect, ef);
                if (ef && effect_init(ef, arg, (int)v->rate) != 0) {
                    Effect *e2 = GP(Effect, s->effect);
                    if (e2) {
                        effect_free(e2);
                        vc_free(e2);
                    }
                    GPSET(s->effect, (Effect *)(void *)0);
                }
            }
            s->flags |= 8;
            break;
        case 6:
            if (len < 4) break;
            memcpy(&arg, rec, 4);
            if (arg < 0 || arg > 0x100000) break;
            if ((uint64_t)(uint32_t)arg * 4u > (uint64_t)(len - 4)) break;
            if (s->effect) effect_set_fir(GP(Effect, s->effect), arg, (const float *)(const void *)(rec + 4));
            break;
        default:
            break;
        }
    }
}

void voc_engine_free(VocEngine *v) {
    if (!v) return;
    VocSynthState *s = &v->st;
    if (s->effect) {
        Effect *ef = GP(Effect, s->effect);
        if (ef) {
            effect_free(ef);
            vc_free(ef);
        }
        GPSET(s->effect, (Effect *)(void *)0);
    }
    if (s->unit) {
        voc_unit_free(GP(VocUnit, s->unit));
        GPSET(s->unit, (VocUnit *)(void *)0);
    }
    if (s->out) vc_free(GP(void, s->out));
    if (s->fmem) vc_free(GP(void, s->fmem));
    if (s->mem) vc_free(GP(void, s->mem));
    if (s->last_lpc) vc_free(GP(void, s->last_lpc));
    vc_event_close(v->ev_stop);
    vc_event_close(v->ev_done);
    vc_free(v);
}

VocSynthState *voc_state_ctor(VocSynthState *s) {
    s->mem = 0;
    s->fmem = 0;
    s->fcoef = 0;
    s->voice = 0;
    s->effect = 0;
    s->last_lpc = 0;
    return s;
}

void *empty_ctor(void *self) { return self; }

LAYOUT(VocEngine, _b0, 0xb0);
LAYOUT(VocEngine, cs, 0x11c);

VocEngine *voc_engine_ctor(VocEngine *v) {
    empty_ctor(v->_1c);
    voc_state_ctor(&v->st);
    v->_b0 = -1;
    v->out = 0;
    v->in = 0;
    v->_00 = 0;
    for (int k = 0; k < 4; k++) v->resample[k] = 0;
    memset(v->cs, 0, sizeof v->cs);
    vc_InitializeCriticalSection(v->cs);
    v->ev_stop = vc_CreateEventA(1, 0);
    v->ev_done = vc_CreateEventA(1, 0);
    v->_a4 = v->_a8 = v->_ac = 0;
    v->_b4 = v->_b8 = 0;
    v->thread = vc_GetCurrentThread();
    static const int32_t prio[7][3] = {
        { -15, -1, 1 }, { -15, -1, 1 }, { -15, -1, 1 }, { -15, 0, 1 }, { -1, 0, 1 }, { 0, 0, 1 }, { 0, 0, 1 },
    };
    for (int i = 0; i < 7; i++)
        for (int k = 0; k < 3; k++) v->prio[i][k] = (uint32_t)prio[i][k];
    v->level = 3;
    return v;
}
