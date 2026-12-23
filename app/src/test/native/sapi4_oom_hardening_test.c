/* SAPI 4 early-OOM and unitsel hardening cases.
 *
 * Build with ASan/UBSan and allocation wrappers:
 *   cc -std=c99 -O1 -g -fsanitize=address,undefined -D_DEFAULT_SOURCE \
 *      -Iapp/src/main/cpp/sapi4/lib -Iapp/src/main/cpp/sapi4/src -Iapp/src/main/cpp/sapi4/port \
 *      -ffunction-sections -fdata-sections -Wl,--gc-sections \
 *      -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc,--wrap=strdup \
 *      app/src/test/native/sapi4_oom_hardening_test.c app/src/main/cpp/sapi4/src/*.c \
 *      app/src/main/cpp/sapi4/lib/sapi4tts.c app/src/main/cpp/sapi4/lib/stubs.c \
 *      app/src/main/cpp/sapi4/port/dllimage.c -lm -pthread \
 *      -o /tmp/sapi4_oom_hardening_test
 *
 * The user_lex case needs TTS_BENCH_SAPI4_DIR with msttssyn.dll; it skips without it.
 */
#include "crt_vc.h"
#include "containers.h"
#include "unitsel.h"
#include "sapi4tts.h"
#include "fe_init.h"
#include "fe_reader.h"
#include "fe_phones.h"
#include "gptr.h"
#include "vcrt.h"
#include "dllimage.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

static long fail_malloc_at, malloc_calls;
static long fail_calloc_at, calloc_calls;
static long fail_realloc_at, realloc_calls;
static long fail_strdup_at, strdup_calls;
static int fail_realloc_all;

extern void *__real_malloc(size_t n);
extern void *__real_calloc(size_t n, size_t s);
extern void *__real_realloc(void *p, size_t n);
extern char *__real_strdup(const char *s);
void *__wrap_malloc(size_t n)
{
    if (fail_malloc_at > 0 && ++malloc_calls == fail_malloc_at) return NULL;
    return __real_malloc(n);
}
void *__wrap_calloc(size_t n, size_t s)
{
    if (fail_calloc_at > 0 && ++calloc_calls == fail_calloc_at) return NULL;
    return __real_calloc(n, s);
}
void *__wrap_realloc(void *p, size_t n)
{
    if (fail_realloc_all) return NULL;
    if (fail_realloc_at > 0 && ++realloc_calls == fail_realloc_at) return NULL;
    return __real_realloc(p, n);
}
char *__wrap_strdup(const char *s)
{
    if (fail_strdup_at > 0 && ++strdup_calls == fail_strdup_at) return NULL;
    return __real_strdup(s);
}
static void reset_fail(void)
{
    fail_malloc_at = fail_calloc_at = fail_realloc_at = fail_strdup_at = 0;
    malloc_calls = calloc_calls = realloc_calls = strdup_calls = 0;
    fail_realloc_all = 0;
}

/* vc_FindFirstFileA must not lose the name array or store NULL on realloc/strdup failure. */
static int test_find_realloc_fail(void)
{
    static const VcFile files[2] = {
        { "a.vce", (const uint8_t *)"", 0 },
        { "b.vce", (const uint8_t *)"", 0 },
    };
    char fd[0x140];
    uint32_t h;
    vc_files_use(files, 2);
    reset_fail();
    fail_realloc_at = 1;
    h = vc_FindFirstFileA("*.vce", fd);
    reset_fail();
    vc_files_use(NULL, 0);
    if (h != 0xffffffffu) {
        fprintf(stderr, "find_realloc_fail: returned handle %u on realloc failure\n", h);
        vc_FindClose(h);
        return 1;
    }
    return 0;
}

static int test_find_second_realloc_fail(void)
{
    static const VcFile files[2] = {
        { "a.vce", (const uint8_t *)"", 0 },
        { "b.vce", (const uint8_t *)"", 0 },
    };
    char fd[0x140];
    uint32_t h;
    vc_files_use(files, 2);
    reset_fail();
    fail_realloc_at = 2;
    h = vc_FindFirstFileA("*.vce", fd);
    reset_fail();
    vc_files_use(NULL, 0);
    if (h != 0xffffffffu) {
        fprintf(stderr, "find_second_realloc_fail: returned handle %u on realloc failure\n", h);
        vc_FindClose(h);
        return 1;
    }
    return 0;
}

static int test_find_strdup_fail(void)
{
    static const VcFile files[2] = {
        { "a.vce", (const uint8_t *)"", 0 },
        { "b.vce", (const uint8_t *)"", 0 },
    };
    char fd[0x140];
    uint32_t h;
    vc_files_use(files, 2);
    reset_fail();
    fail_strdup_at = 1;
    h = vc_FindFirstFileA("*.vce", fd);
    reset_fail();
    vc_files_use(NULL, 0);
    if (h != 0xffffffffu) {
        fprintf(stderr, "find_strdup_fail: returned handle %u on strdup failure\n", h);
        vc_FindClose(h);
        return 1;
    }
    return 0;
}

/* unit_prosody must reject n > u->cap before writing recs[1] past a one-record allocation. */
static int test_prosody_cap_oob(void)
{
    UnitStage u;
    PhoneIn ph[2];
    UnitOutBuf out = { NULL, 0 };
    int32_t last = 0;
    memset(&u, 0, sizeof u);
    memset(ph, 0, sizeof ph);
    u.cap = 1;
    u.sil_phone = 0;
    u.recs = (UnitRec *)vc_malloc(sizeof(UnitRec));
    u.ids = (int16_t *)vc_malloc(2);
    u.senones = (int16_t *)vc_malloc(2);
    if (!u.recs || !u.ids || !u.senones) return 1;
    memset(u.recs, 0, sizeof(UnitRec));
    strcpy(ph[0].name, "SIL");
    strcpy(ph[1].name, "AA");
    ph[0].nstates = ph[1].nstates = 1;
    int rc = unit_prosody(&u, ph, 2, &last, 0, &out);
    vc_free(u.recs); vc_free(u.ids); vc_free(u.senones);
    if (rc >= 0) {
        fprintf(stderr, "prosody_cap_oob: accepted n > cap\n");
        return 1;
    }
    return 0;
}

static int test_intvec_oom(void)
{
    IntVec v;
    memset(&v, 0, sizeof v);
    v.data = (int32_t *)vc_malloc(sizeof(int32_t));
    if (!v.data) return 1;
    v.data[0] = 7;
    v.count = 1;
    v.cap = 1;
    v.step = 1;
    reset_fail();
    fail_realloc_at = 1;
    int32_t rc = intvec_append(&v, 9);
    reset_fail();
    if (rc >= 0 || !v.data || v.count != 1 || v.cap != 1 || v.data[0] != 7) {
        fprintf(stderr, "intvec_oom: state corrupted or write to NULL (rc=%d)\n", (int)rc);
        vc_free(v.data);
        return 1;
    }
    vc_free(v.data);
    return 0;
}

static int test_vecarray_init_oom(void)
{
    VecArray a;
    vecarray_ctor(&a);
    reset_fail();
    fail_realloc_at = 1;
    int rc = vecarray_init(&a, 2, 10, -1);
    reset_fail();
    if (rc == 0) {
        /* Old code claimed success with NULL data and crashed on the next append. */
        vecarray_append(&a, 0, 5);
        vecarray_destroy(&a);
        return 1;
    }
    vecarray_destroy(&a);
    return 0;
}

static int test_blob_copy_oom(void)
{
    uint8_t src[0x50];
    Blob b;
    memset(src, 0x5a, sizeof src);
    memset(&b, 0, sizeof b);
    reset_fail();
    fail_malloc_at = 1;
    int rc = blob_copy80(src, &b);
    reset_fail();
    if (rc != 0 || b.data != NULL) {
        fprintf(stderr, "blob_copy_oom: expected failure with NULL data\n");
        if (b.data) vc_free(b.data);
        return 1;
    }
    return 0;
}

/* user_lex_find must tolerate a NULL UserLex from an early build failure. */
static int test_user_lex_null(void)
{
    const char *dir = getenv("TTS_BENCH_SAPI4_DIR");
    char path[1200];
    if (!dir || !*dir) return 0;
    snprintf(path, sizeof path, "%s/msttssyn.dll", dir);
    if (s4_init(path) < 0) return 0;
    if (user_lex_find("hello", NULL) != 0) {
        fprintf(stderr, "user_lex_null: lookup on NULL lexicon returned a value\n");
        return 1;
    }
    return 0;
}

/* Each of the first three built-in lexicon allocations may fail without crashing or leaking;
 * on failure the shared reference count stays 0 and *out stays NULL. */
static int test_user_lex_builtin_oom(void)
{
    const char *dir = getenv("TTS_BENCH_SAPI4_DIR");
    char path[1200];
    if (!dir || !*dir) return 0;
    snprintf(path, sizeof path, "%s/msttssyn.dll", dir);
    if (s4_init(path) < 0) return 0;
    for (long at = 1; at <= 3; at++) {
        GPTR(UserLex) out = (UserLex *)(void *)0x1;
        *DLLVAR(int32_t, 0x63738518) = 0;
        *DLLPTR(UserLex, 0x63738b68) = NULL;
        reset_fail();
        fail_malloc_at = at;
        user_lex_builtin(&out);
        reset_fail();
        if (out != NULL || *DLLVAR(int32_t, 0x63738518) != 0) {
            fprintf(stderr, "user_lex_builtin_oom at %ld: out=%p refs=%d\n", at, (void *)out,
                    *DLLVAR(int32_t, 0x63738518));
            /* Free only if the implementation already claimed success (not expected). */
            return 1;
        }
    }
    return 0;
}

static int make_user_lex_file(char *dir, size_t cap)
{
    snprintf(dir, cap, "/tmp/sapi4_oom_lex_%ld", (long)getpid());
    char lexdir[512];
    snprintf(lexdir, sizeof lexdir, "%s/Lex", dir);
    mkdir(dir, 0700);
    mkdir(lexdir, 0700);
    char path[1024];
    snprintf(path, sizeof path, "%s/User.lex", lexdir);
    FILE *f = fopen(path, "wb");
    if (!f) return 0;
    fputs("[MSTTSUSERLEXVER100]\r\nhello\tHH AH L OW1\r\n", f);
    fclose(f);
    return 1;
}

/* user_lex_load allocation failures (file buffer, entry array, entry/word/pron and
 * pronunciation conversion) must return an error and leave t empty, without leaks. */
static int test_user_lex_load_oom(void)
{
    const char *voice_dir = getenv("TTS_BENCH_SAPI4_DIR");
    if (!voice_dir || !*voice_dir) return 0;
    char dll[1200], dir[256], mod[1024];
    snprintf(dll, sizeof dll, "%s/msttssyn.dll", voice_dir);
    if (s4_init(dll) < 0) return 0;
    if (!make_user_lex_file(dir, sizeof dir)) return 0;
    /* module_dir separates on backslash; vc_CreateFileA maps it back to '/'. */
    for (size_t i = 0; dir[i]; i++) mod[i] = dir[i] == '/' ? '\\' : dir[i];
    size_t dl = strlen(dir);
    snprintf(mod + dl, sizeof mod - dl, "\\msttssyn.dll");
    vc_set_module_path(mod);
    vc_set_user_name("User");
    int failed = 0;
    for (long at = 1; at <= 10; at++) {
        UserLex t;
        memset(&t, 0, sizeof t);
        reset_fail();
        fail_malloc_at = at;
        int32_t rc = user_lex_load(&t);
        reset_fail();
        if (rc < 0) {
            failed++;
            if (t.count != 0 || t.cap != 0 || t.entries != NULL) {
                fprintf(stderr, "user_lex_load_oom at %ld: partial state count=%d cap=%d entries=%p\n",
                        at, t.count, t.cap, (void *)GP(void, t.entries));
                return 1;
            }
        } else {
            /* success (past the last allocation): free it cleanly */
            for (int32_t i = 0; i < t.count; i++) {
                LexEntry *x = GP(LexEntry, GP(GPTR(LexEntry), t.entries)[i]);
                vc_free(GPN(char, x->word));
                vc_free(GPN(char, x->pron));
                vc_free(x);
            }
            vc_free(GP(void, t.entries));
        }
    }
    char lexdir[512], path[1024];
    snprintf(lexdir, sizeof lexdir, "%s/Lex", dir);
    snprintf(path, sizeof path, "%s/User.lex", lexdir);
    unlink(path); rmdir(lexdir); rmdir(dir);
    if (failed < 5) {
        fprintf(stderr, "user_lex_load_oom: too few injected failures (%d)\n", failed);
        return 1;
    }
    return 0;
}

/* A failed table growth during insertion must not change the phrase length or report an
 * extra inserted unit; a later call with normal memory must still work. */
static int test_lattice_apply_realloc_oom(void)
{
    UnitStage u;
    AltRules rules;
    AltBucket b;
    int32_t res[1] = { 2 };
    VecArray va;
    const char *keys[1] = { "A" };
    const uint8_t flags[1] = { 0 }, nleft[1] = { 0 }, nright[1] = { 0 };
    const char *tails[1] = { "X" };
    const int16_t nunits[1] = { 1 };
    const int16_t up_data[1] = { (int16_t)0x8000 };
    const int16_t *units[1] = { up_data };
    const uint8_t bounds[2] = { 0, 0 };
    PhoneIn *ph;
    GPTR(PhoneIn) php;
    int32_t n = 1, rc;
    memset(&u, 0, sizeof u);
    memset(&rules, 0, sizeof rules);
    memset(&b, 0, sizeof b);
    memset(&va, 0, sizeof va);
    b.first_id = 1; b.count = 1;
    b.flags = (GPTR(const uint8_t))(const void *)flags; b.keys = (GPTR(GPTR(const char)))(const void *)keys;
    b.nleft = (GPTR(const uint8_t))(const void *)nleft; b.nright = (GPTR(const uint8_t))(const void *)nright;
    b.tails = (GPTR(GPTR(const char)))(const void *)tails;
    b.nunits = (GPTR(const int16_t))(const void *)nunits; b.units = (GPTR(GPTR(const int16_t)))(const void *)units;
    rules.bucket[0] = &b;
    u.lattice = &rules;
    u.senone_base = 1;
    u.tree = NULL; u.tree_mode = 1;
    u.cap = 1;
    u.recs = (UnitRec *)vc_malloc(sizeof(UnitRec));
    u.ids = (int16_t *)vc_malloc(2);
    u.senones = (int16_t *)vc_malloc(2);
    ph = (PhoneIn *)vc_malloc(sizeof(PhoneIn) * 2);
    if (!u.recs || !u.ids || !u.senones || !ph) return 1;
    memset(u.recs, 0, sizeof(UnitRec));
    memset(ph, 0, sizeof(PhoneIn) * 2);
    u.ids[0] = 1; u.senones[0] = 0; u.recs[0].phone = 1;
    strcpy(ph[0].name, "AA"); ph[1].name[0] = 0;
    php = ph;
    va.result = res;
    /* Persistent realloc failure used to leave j unchanged and spin in the outer loop. */
    fail_realloc_all = 1;
    rc = unit_lattice_apply(&u, &php, &n, 1, &va, (uint8_t *)bounds);
    fail_realloc_all = 0;
    if (rc != 1 || n != 1) {
        fprintf(stderr, "lattice_apply_realloc_oom: all-realloc failure rc=%d n=%d\n", rc, n);
        vc_free(GP(PhoneIn, php)); vc_free(u.recs); vc_free(u.ids); vc_free(u.senones);
        return 1;
    }
    /* Fail each of the table allocations in turn (recs, ids, senones) and the phone
       realloc.  Every failure must leave n and rc at the original 1 (no partial insert). */
    for (long at = 1; at <= 4; at++) {
        reset_fail();
        fail_realloc_at = at;
        rc = unit_lattice_apply(&u, &php, &n, 1, &va, (uint8_t *)bounds);
        reset_fail();
        if (rc != 1 || n != 1) {
            fprintf(stderr, "lattice_apply_realloc_oom at %ld: rc=%d n=%d\n", at, rc, n);
            vc_free(GP(PhoneIn, php)); vc_free(u.recs); vc_free(u.ids); vc_free(u.senones);
            return 1;
        }
    }
    vc_free(GP(PhoneIn, php)); vc_free(u.recs); vc_free(u.ids); vc_free(u.senones);
    return 0;
}

/* The built-in lexicon does not need the user file; this also checks that the success path
 * still builds a usable table after the OOM attempts. */
static int test_user_lex_builtin_success(void)
{
    const char *dir = getenv("TTS_BENCH_SAPI4_DIR");
    char path[1200];
    if (!dir || !*dir) return 0;
    snprintf(path, sizeof path, "%s/msttssyn.dll", dir);
    if (s4_init(path) < 0) return 0;
    {
        GPTR(UserLex) out = NULL;
        *DLLVAR(int32_t, 0x63738518) = 0;
        *DLLPTR(UserLex, 0x63738b68) = NULL;
        user_lex_builtin(&out);
        if (!out || *DLLVAR(int32_t, 0x63738518) != 1) {
            fprintf(stderr, "user_lex_builtin_success: build failed\n");
            return 1;
        }
        if (user_lex_find("not-a-word", GP(const UserLex, out)) != 0) {
            fprintf(stderr, "user_lex_builtin_success: unexpected lookup hit\n");
            return 1;
        }
        UserLex *u = GP(UserLex, out);
        if (u->entries) {
            for (int32_t i = 0; i < u->count; i++) vc_free(GP(LexEntry, GP(GPTR(LexEntry), u->entries)[i]));
            vc_free(GP(void, u->entries));
        }
        vc_free(u);
        *DLLVAR(int32_t, 0x63738518) = 0;
    }
    return 0;
}

/* fe_entries_init must not write the sentinel through a NULL allocation. */
static int test_fe_entries_init_oom(void)
{
    FrontEnd fe;
    memset(&fe, 0, sizeof fe);
    reset_fail();
    fail_malloc_at = 1;
    fe_entries_init(&fe);
    reset_fail();
    if (GP(FeEntry, fe.entries) != NULL || fe.cap != 0 || fe.last != -1) {
        fprintf(stderr, "fe_entries_init_oom: bad state on failure\n");
        return 1;
    }
    fe_entries_init(&fe);
    if (!GP(FeEntry, fe.entries) || fe.cap != 0x32 || fe.last != -1 ||
        GP(FeEntry, fe.entries)[fe.cap - 1].pos != 2000000000) {
        fprintf(stderr, "fe_entries_init_oom: recovery failed\n");
        return 1;
    }
    vc_free(GP(FeEntry, fe.entries));
    return 0;
}

/* phrase_init's phone_pos allocation failure must not write through NULL. */
static int test_phrase_init_phone_pos_oom(void)
{
    static Prosody p;
    static uint8_t secdata[1];
    static int image_ready;
    uint8_t ev[24];
    int32_t marks[4];
    if (!image_ready) {
        static const DllBlobSection sec = { 0, 1, secdata };
        DllBlob blob = { 0x63739000u - 0x63670000u, 1, &sec, 0, NULL };
        if (!dll_image_use(&blob)) return 1;
        image_ready = 1;
    }
    memset(&p, 0, sizeof p);
    memset(ev, 0, sizeof ev);
    memset(marks, 0, sizeof marks);
    *(int32_t *)(void *)ev = 4;
    *(int32_t *)(void *)(ev + 0xc) = 7;
    reset_fail();
    fail_malloc_at = 10;   /* after the nine string copies */
    int rc = phrase_init(&p, "x", "x", "x", "x", "x", "x", "x", "x", "x", 1, ev, marks);
    reset_fail();
    phrase_free(&p, 0);
    if (rc == 0) {
        fprintf(stderr, "phrase_init_phone_pos_oom: failure not reported\n");
        return 1;
    }
    return 0;
}

int main(int argc, char **argv)
{
    const char *which = argc > 1 ? argv[1] : NULL;
    int bad = 0;
#define RUN(name, fn) do { if (!which || !strcmp(which, name)) { int r_ = (fn)(); fprintf(stderr, "%s: %s\n", name, r_ ? "FAIL" : "ok"); bad |= r_; } } while (0)
    RUN("fe_entries_init_oom", test_fe_entries_init_oom);
    RUN("phrase_init_phone_pos_oom", test_phrase_init_phone_pos_oom);
    RUN("find_realloc_fail", test_find_realloc_fail);
    RUN("find_second_realloc_fail", test_find_second_realloc_fail);
    RUN("find_strdup_fail", test_find_strdup_fail);
    RUN("prosody_cap_oob", test_prosody_cap_oob);
    RUN("intvec_oom", test_intvec_oom);
    RUN("vecarray_init_oom", test_vecarray_init_oom);
    RUN("blob_copy_oom", test_blob_copy_oom);
    RUN("lattice_apply_realloc_oom", test_lattice_apply_realloc_oom);
    RUN("user_lex_null", test_user_lex_null);
    RUN("user_lex_builtin_oom", test_user_lex_builtin_oom);
    RUN("user_lex_load_oom", test_user_lex_load_oom);
    RUN("user_lex_builtin_success", test_user_lex_builtin_success);
#undef RUN
    if (bad) { fprintf(stderr, "sapi4_oom_hardening_test: FAILED\n"); return 1; }
    if (!which) fprintf(stderr, "sapi4_oom_hardening_test: ok\n");
    return 0;
}
