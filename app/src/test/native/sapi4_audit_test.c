/* SAPI 4 residual defect audit tests: malformed data, API boundaries and allocation failures.
 * Build with ASan/UBSan:
 *   cc -std=c99 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined -D_DEFAULT_SOURCE \
 *      -Iapp/src/main/cpp/sapi4/lib -Iapp/src/main/cpp/sapi4/src -Iapp/src/main/cpp/sapi4/port \
 *      -ffunction-sections -fdata-sections -Wl,--gc-sections app/src/test/native/sapi4_audit_test.c \
 *      app/src/main/cpp/sapi4/src/containers.c app/src/main/cpp/sapi4/src/voices.c \
 *      app/src/main/cpp/sapi4/src/effect.c app/src/main/cpp/sapi4/src/queue.c \
 *      app/src/main/cpp/sapi4/src/userlex.c app/src/main/cpp/sapi4/src/fe_lexer.c \
 *      app/src/main/cpp/sapi4/src/tags.c app/src/main/cpp/sapi4/src/fe_text.c \
 *      app/src/main/cpp/sapi4/src/fe_small.c app/src/main/cpp/sapi4/src/synload.c \
 *      app/src/main/cpp/sapi4/src/fe_input.c app/src/main/cpp/sapi4/src/fe_split.c \
 *      app/src/main/cpp/sapi4/src/vcrt.c -lm
 * Run one case: /tmp/sapi4_audit_test <case>; no argument runs all and stops at first crash.
 */
#include <assert.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "gptr.h"
#include "containers.h"
#include "voices.h"
#include "effect.h"
#include "queue.h"
#include "fe_init.h"
#include "fe_lexer.h"
#include "tags.h"
#include "fe_text.h"
#include "fe_split.h"
#include "voice.h"
#include "unitsel.h"
#include "vcrt.h"

/* ---- fake DLL data image and pointer slots ---- */
#define DLL_BASE 0x63670000u
#define DLL_SIZE 0x100000u
static uint8_t dll_mem[DLL_SIZE];
static void *dll_slots[DLL_SIZE / 4];
uint8_t *decomp_image_base = NULL;
uint32_t decomp_image_size = 0;
void **decomp_ptr_slots = NULL;

static size_t dll_off(uint32_t addr)
{
    assert(addr >= DLL_BASE && addr - DLL_BASE < DLL_SIZE);
    return (size_t)(addr - DLL_BASE);
}
void *decomp_dll_data(uint32_t addr) { return dll_mem + dll_off(addr); }
void **decomp_dll_ptr(uint32_t addr) { return &dll_slots[dll_off(addr) / 4u]; }
static void put_bytes(uint32_t addr, const void *src, size_t n) { memcpy(dll_mem + dll_off(addr), src, n); }
static void put_str(uint32_t addr, const char *s) { put_bytes(addr, s, strlen(s) + 1); }
static void put_u16(uint32_t addr, const char *s)
{
    uint8_t *p = dll_mem + dll_off(addr);
    for (size_t i = 0; i <= strlen(s); i++) {
        p[2 * i] = (uint8_t)s[i];
        p[2 * i + 1] = 0;
    }
}
static void put_ptr_slot(uint32_t addr, void *p) { dll_slots[dll_off(addr) / 4u] = p; }
static void put_u32(uint32_t addr, uint32_t v) { put_bytes(addr, &v, 4); }

/* ---- allocation shim with a single failure switch ---- */
static long alloc_calls, fail_at;
static int alloc_failed;
static void alloc_reset(void) { alloc_calls = 0; fail_at = 0; alloc_failed = 0; }
static int alloc_should_fail(void)
{
    alloc_calls++;
    if (fail_at > 0 && alloc_calls == fail_at) { alloc_failed = 1; return 1; }
    return 0;
}
void *vc_malloc(size_t n) { return alloc_should_fail() ? NULL : malloc(n ? n : 1); }
void *vc_calloc(size_t n, size_t s) { return alloc_should_fail() ? NULL : calloc(n ? n : 1, s ? s : 1); }
void *vc_realloc(void *p, size_t n) { return alloc_should_fail() ? NULL : realloc(p, n ? n : 1); }
void vc_free(void *p) { free(p); }
void vc_EnterCriticalSection(void *cs) { (void)cs; }
void vc_LeaveCriticalSection(void *cs) { (void)cs; }
void vc_InitializeCriticalSection(void *cs) { (void)cs; }
uint32_t vc_CreateEventA(int32_t manual, int32_t initial) { static uint32_t h = 0x10000; (void)manual; (void)initial; return ++h; }
int32_t vc_SetEvent(uint32_t h) { (void)h; return 1; }
int32_t vc_ResetEvent(uint32_t h) { (void)h; return 1; }
void vc_event_close(uint32_t h) { (void)h; }
int vc_rand(void) { return 1; }

/* ---- stream/CRT stubs used by the loaders ---- */
typedef struct FStm { const uint8_t *data; uint32_t len, pos; } FStm;
static FStm fstm;
int32_t vc_stg_open_stream(void *stg, const uint16_t *name, void **stm)
{
    (void)stg; (void)name;
    if (!stm) return (int32_t)0x80030002u;
    *stm = &fstm;
    return 0;
}
int32_t vc_stm_size(void *stm, uint32_t *size)
{
    if (!stm || !size) return (int32_t)0x80030002u;
    *size = ((FStm *)stm)->len;
    return 0;
}
int32_t vc_stm_read(void *stm, void *buf, uint32_t n, uint32_t *got)
{
    FStm *s = stm;
    if (got) *got = 0;
    if (!s) return (int32_t)0x80030002u;
    uint32_t k = s->pos < s->len ? s->len - s->pos : 0;
    if (k > n) k = n;
    if (k && !buf) return (int32_t)0x8007000eu;
    if (k) memcpy(buf, s->data + s->pos, k);
    s->pos += k;
    if (got) *got = k;
    return 0;
}
uint32_t vc_com_release(void *obj) { (void)obj; return 0; }

/* ---- userlex file/user stubs ---- */
static char fake_module[1024], fake_user[300];
static uint32_t fake_last_error;
uint32_t vc_GetModuleFileNameA(uint32_t hmod, char *buf, uint32_t n)
{
    (void)hmod;
    size_t l = strlen(fake_module);
    if (!n) return 0;
    if (l >= n) l = n - 1;
    memcpy(buf, fake_module, l);
    buf[l] = 0;
    return (uint32_t)l;
}
int32_t vc_GetUserNameA(char *buf, uint32_t *n)
{
    size_t l = strlen(fake_user) + 1;
    if (!buf || !n) return 0;
    if (*n < l) { *n = (uint32_t)l; return 0; }
    memcpy(buf, fake_user, l);
    *n = (uint32_t)l;
    return 1;
}
uint32_t vc_CreateFileA(const char *path, uint32_t access, uint32_t share, uint32_t disposition, uint32_t flags)
{
    (void)path; (void)access; (void)share; (void)disposition; (void)flags;
    fake_last_error = 2;
    return 0xffffffffu;
}
uint32_t vc_GetFileSize(uint32_t h) { (void)h; fake_last_error = 6; return 0xffffffffu; }
int32_t vc_ReadFile(uint32_t h, void *buf, uint32_t n, uint32_t *got) { (void)h; (void)buf; (void)n; if (got) *got = 0; return 0; }
int32_t vc_CloseHandle(uint32_t h) { (void)h; return 1; }
uint32_t vc_GetLastError(void) { return fake_last_error; }

/* ---- individual checks ---- */

static int test_mode_info_long_strings(void)
{
    uint8_t id[16]; memset(id, 0x11, sizeof id); put_bytes(0x6369f1b8u, id, sizeof id);
    put_u16(0x6371ef44u, "Microsoft Speech Synthesis Engine");
    VoiceHdr h; memset(&h, 0x41, sizeof h);
    TtsModeInfo out; memset(&out, 0, sizeof out);
    mode_info(&h, &out);
    assert(out.mfg[0x105] == 0);
    assert(out.mode_name[0x105] == 0);
    assert(out.speaker[0x105] == 0);
    assert(out.style[0x105] == 0);
    assert(out.mfg[0] == 0x4141);
    return 0;
}

static int test_phone_line_overflow(void)
{
    put_str(0x6371efe4u, "%s(%d)");
    char line[512];
    memset(line, 'A', 220);
    strcpy(line + 220, " 0 1 1 0\r");
    fstm.data = (const uint8_t *)line; fstm.len = (uint32_t)strlen(line); fstm.pos = 0;
    NamedTable *ps = NULL;
    GPTR(NamedTable) out = 0;
    int32_t rc = phoneset_load((void *)1, "PhoneFile", &out);
    ps = GP(NamedTable, out);
    assert(rc == 0 && ps != NULL && ps->count == 1);
    assert(ps->items != NULL);
    phoneset_free(ps);
    return 0;
}

static int test_tag_parse_long(void)
{
    size_t n = 1200;
    char *tag = vc_malloc(n + 1);
    assert(tag);
    tag[0] = '\\';
    memset(tag + 1, '1', n - 1);
    tag[n] = 0;
    TagOut out; memset(&out, 0, sizeof out);
    int rc = tag_parse(tag, &out);
    assert(rc == 1);
    assert(out.code == 0xb);
    assert(out.text_bytes == (int32_t)(n * 2));
    assert(out.text != NULL);
    vc_free(out.text);
    vc_free(tag);
    return 0;
}

static int test_effect_invalid_mode_and_fir_oom(void)
{
    Effect e; memset(&e, 0, sizeof e);
    effect_ctor(&e);
    assert(effect_init(&e, 100, 22050) == 2);
    assert(e.nstages == 0);
    float buf[4] = { 0, 0, 0, 0 };
    Allpass ap; memset(&ap, 0, sizeof ap);
    ap.gain = 0.0f; ap.len = 4; ap.buf = buf; ap.wr = buf; ap.rd = buf; ap.end = buf + 4; ap.fir = NULL;
    e.nstages = 1; e.stage[0] = &ap; e.shrink = 1.0f; e.chunk = 4; e.ncoef = 0;
    float coef[4] = { 0, 0, 0, 0 };
    alloc_reset(); fail_at = 1;
    effect_set_fir(&e, 4, coef);
    alloc_reset();
    float in[1] = { 1.0f }, out = 0.0f;
    effect_allpass(&e, &ap, 1, in, &out);
    assert(isfinite(out));
    return 0;
}

static int test_queue_grow_overflow(void)
{
    Queue q; memset(&q, 0, sizeof q);
    assert(queue_grow(&q, 0x80000000u) == 0);
    assert(q.items == NULL && q.cap_bytes == 0);
    return 0;
}

static int test_hash_oom_and_overflow(void)
{
    alloc_reset(); fail_at = 1;
    assert(phoneset_new(1) == NULL);
    alloc_reset(); fail_at = 2;
    assert(phoneset_new(1) == NULL);
    alloc_reset();
    assert(hash_new(0x7fffffff) == NULL);
    alloc_reset(); fail_at = 1;
    HashTable *t = hash_new(4);
    alloc_reset();
    assert(t == NULL);
    t = hash_new(4);
    assert(t != NULL);
    static const char *keys[] = { "a", "b", "c", "d", "e", "f", "g" };
    for (int i = 0; i < 6; i++) assert(hash_add_grow(t, keys[i], i) == 0);
    alloc_reset(); fail_at = 1;
    (void)hash_add_grow(t, keys[6], 6);
    int32_t v = -1;
    alloc_reset();
    assert(hash_lookup(t, keys[0], &v) == 0 && v == 0);
    assert(t->entries != NULL);
    vc_free(t->entries);
    vc_free(t);
    return 0;
}

static int test_userlex_path_and_pron(void)
{
    put_str(0x6371c578u, "%s\\Lex\\%s.lex");
    memset(fake_module, 'm', 220);
    fake_module[220] = '\\';
    strcpy(fake_module + 221, "msttssyn.dll");
    memset(fake_user, 'u', 80);
    fake_user[80] = 0;
    fake_last_error = 0;
    UserLex t; memset(&t, 0, sizeof t);
    int32_t rc = user_lex_load(&t);
    assert(rc <= 0);
    put_str(0x6371c0c4u, "aa");
    put_str(0x6371c0c0u, "xx");
    GPTR(char) out = 0;
    rc = lex_pron_convert(" A", &out);
    assert(rc == 0);
    if (out) vc_free(GP(char, out));
    return 0;
}

static int test_lexer_long_and_onepast(void)
{
    memset(dll_mem, 0, sizeof dll_mem);
    put_u32(0x63735244u, 0);
    put_u32(0x637353a4u, 0);
    put_bytes(0x637399dbu, "\0", 1);
    int32_t *cls = (int32_t *)(dll_mem + dll_off(LEX_CLASS));
    cls[(unsigned char)'a'] = 0x12;
    char *one = vc_malloc(1);
    assert(one);
    one[0] = 'a';
    Lexer lx; TextSpan sp;
    lex_init(&lx, one, 1);
    lex_next(&lx, &sp);
    assert(sp.f4 == 0xd);
    vc_free(one);
    char *longw = vc_malloc(601);
    assert(longw);
    memset(longw, 'a', 600); longw[600] = 0;
    assert(lex_title(longw, 600, 0) == 0);
    memset(longw, 'A', 600);
    (void)lex_abbrev(longw, 600);
    vc_free(longw);
    return 0;
}

static int test_txt_rewrite_oom(void)
{
    put_str(0x6371f6b8u + 30u * (uint32_t)'_', "underscore");
    put_str(0x6371da30u, " ");
    alloc_reset(); fail_at = 2;
    GPTR(char) out = (GPTR(char))(uintptr_t)0x1234;
    int r = txt_rewrite("\033" "AP __", &out, 0);
    alloc_reset();
    assert(out == (GPTR(char))(uintptr_t)0x1234);
    (void)r;
    return 0;
}

static int test_word_number_name_long(void)
{
    for (int i = 0; i < 10; i++)
        dll_slots[dll_off(0x637336b0u) / 4u + (size_t)i] = (void *)"";
    char *word = vc_malloc(601);
    assert(word);
    memset(word, 'A', 600);
    word[600] = 0;
    (void)word_number_name(word, 600);
    vc_free(word);
    return 0;
}

static int test_voc_init_short_record(void)
{
    /* one ModeTable at fake DLL global 0x63738bc0 */
    static ModeTable mt[2];
    static ModeTable *mtp[2];
    static const uint8_t *modes[2];
    uint8_t *cfg = vc_malloc(0xb24);   /* ends right where record 0's payload begins */
    assert(cfg);
    memset(cfg, 0, 0xb24);
    uint32_t one = 1, key = 4, len = 0;
    memcpy(cfg + 0xb18, &one, 4);
    memcpy(cfg + 0xb1c, &key, 4);
    memcpy(cfg + 0xb20, &len, 4);
    memset(mt, 0, sizeof mt);
    modes[1] = cfg;
    mt[0].count = 1;
    mt[0].modes = (GPTR(GPTR(const uint8_t)))(void *)modes;
    mtp[0] = &mt[0]; mtp[1] = NULL;
    put_ptr_slot(0x63738bc0u, mtp);
    VocEngine v; memset(&v, 0, sizeof v);
    v.mode = 0; v.style = 0; v.rate = 22050;
    voc_init(&v, 1);
    assert(v.st.effect == NULL);
    vc_free(cfg);
    return 0;
}

typedef struct { const char *name; int (*fn)(void); } Case;
static const Case cases[] = {
    { "mode_info_long_strings", test_mode_info_long_strings },
    { "phone_line_overflow", test_phone_line_overflow },
    { "tag_parse_long", test_tag_parse_long },
    { "effect_invalid_mode_and_fir_oom", test_effect_invalid_mode_and_fir_oom },
    { "queue_grow_overflow", test_queue_grow_overflow },
    { "hash_oom_and_overflow", test_hash_oom_and_overflow },
    { "userlex_path_and_pron", test_userlex_path_and_pron },
    { "lexer_long_and_onepast", test_lexer_long_and_onepast },
    { "txt_rewrite_oom", test_txt_rewrite_oom },
    { "word_number_name_long", test_word_number_name_long },
    { "voc_init_short_record", test_voc_init_short_record },
};

int main(int argc, char **argv)
{
    const char *which = argc > 1 ? argv[1] : NULL;
    int bad = 0;
    for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
        if (which && strcmp(which, cases[i].name) != 0) continue;
        alloc_reset();
        int r = cases[i].fn();
        fprintf(stderr, "%s: %s\n", cases[i].name, r ? "FAIL" : "ok");
        bad |= r;
    }
    if (bad) return 1;
    return 0;
}
