# Bug audit and cleanup log

Audit date: 2026-12-23. Scope: every tracked source, test, build and documentation
file. The audit used parallel file-by-file reviews, ASan/UBSan runs, randomized
corrupt-input tests, a scalar-vs-SIMD kernel test, and the existing native and JVM
test suites. PCM digests stayed identical on all 20 voices and four texts on x86
and on AArch64 under qemu-user (80/80). The ARMv7 qemu run now matches 80/80 after the
Eva ARMv7 `tanhf` rounding fix (it matched 76/80 before that fix; see the fixed table).

## Fixed bugs (proved or high-confidence)

### Android, Kotlin, JNI and profiling

| Area | Bug | Proof / test | Fix |
|---|---|---|---|
| JNI profiler | UTF-8 copy into a 64-byte row could write up to 3 bytes per UTF-16 unit after checking only UTF-16 length | `PcmStreamTest` `copyInto64` (40 `é` = 80 bytes) under ASan | Shared `jni_copy_utf8` bounds check and OOM propagation |
| CAB extractor | Folder index past folder count threw `IndexOutOfBoundsException`; `coffFiles` was sign-extended | `CabExtractorTest` malformed folder case | Reject as `IOException`; mask to unsigned 32-bit |
| CAB extractor | Output close failure was swallowed | `CabExtractorTest` | Propagate close error when extraction otherwise succeeded |
| Voice catalog / UI | Empty or corrupt voice files counted as installed; OneCore lookup was case-sensitive | `VoiceDataCheckTest` | Require non-empty regular files and case-insensitive lookup |
| Voice installer | Any SAPI 5 SDK file >= 60 MB counted as complete, keeping a truncated 60–71 MB cache forever | `DownloadCheckTest` exact-size check | Exact size check, atomic move, temp extraction, delete damaged cache |
| Voice installer | Truncated `Data.Cab` entry accepted when Inflater did not finish | `DownloadCheckTest` | Throw `IOException` when stream is unfinished |
| File download | HTTP 200 after a partial file reset the file but reported old progress | `DownloadCheckTest` local HTTP server | Start progress at 0 after reset |
| Sapple voice extract | Failed copy left a partial file in place | Sapple extraction path | Write `.part` and move atomically |
| Sapple voice cache | Cached IPA was accepted by size only; a 199,534,081-byte sparse wrong-content file passed (`PROBE_FAIL`) | `SappleVoicesCacheTest` (2 tests); local probe passes after (`PROBE_OK`) | Verify size and SHA-256 before use; log cache read failures |
| TTS service | Warm-up/load thread could publish a worker after `onDestroy`, leaking a bound process | Lifecycle review / compile check | Locked `publishWorker` / `takeWorkerOnDestroy`; retire late workers |
| TTS service | `onDestroy` could block the main thread up to 5 s | Lifecycle review | Retire worker and close fallback on a daemon thread |
| Fallback TTS | Candidate construction/init exception could leak candidates or abort fallback | Review | Log and continue to the next engine; close candidates on failure; catch binder `stop`/`close` errors |
| Default voice cache | Storage migration could leave a cached `null` default voice | `VoiceDataCheckTest` / review | `VoiceCatalog.invalidateSavedCache()` after migration |
| Profiler | Partial row leaked into snapshot; `prof_mark_speak_start` read start time unlocked | Profile-build `PcmStreamTest` truncation test | Terminate at last full row; use the table lock |
| Activity lifecycle | Download/refresh threads held Activities; UI callbacks could post after `onDestroy`; small file checks ran on the main thread | `UiCallbackGateTest.kt`; Kotlin stub compile check | `UiCallbackGate`/`ActivityJobs` with weak Activity reference, application context, generation guards; disk checks moved off main thread; close gate/jobs in `onDestroy` |

### OneCore engine (including Eva NN and front end)

| Area | Bug | Proof / test | Fix |
|---|---|---|---|
| Eva AVX2 | `lin16_quantize_avx2` saturated with `packs_epi32`; all-zero input gave 32767 vs scalar -32768 | `eva_dot_host_test` all-zero/±0/NaN cases | Sign-extend low 16 bits before packing |
| Eva AVX2 | `lin8_mv4_avx2` had no scalar tail for `inpad` not a multiple of 16 | `eva_dot_host_test` odd/zero lengths, sweep 0..257 | Added exact scalar tail |
| Eva loader | Corrupt TDAT offsets/counts read past mapped file or created bogus nets; `zeros` leak on failed LSTM init | `eva_dot_host_test` malformed TDAT cases under ASan/UBSan | Bounds-check offsets, dimensions, layers, weights, biases, rowscales and allocations |
| Eva codec/math | Non-finite rows diverged between SIMD and scalar quantisers | `eva_dot_host_test` NaN/Inf frame | Finite check; scalar fallback for non-finite rows |
| Eva file mapping | `fseek` failure/null path ignored | Review / test | Validate arguments, size and seek errors |
| Eva pool | Mutex/cond init and pool failure paths unchecked | Pool stress in `eva_dot_host_test` | Check init, guard reset/forward and failed allocations |
| FST PM | `sy[0]/sy[1]` symbol kinds were lost in a cleanup edit: symbol 1 became epsilon instead of "other character" | Diff audit | Restored `SY_EPS` / `SY_OTHER` |
| FST PM | Property parser lacked depth limit; block-size arithmetic could wrap | `onecore_bounds_host_test` / review | Checked arithmetic and guarded recursion depth |
| Lexicon | Malformed lexicon caused divide-by-zero and Huffman OOB walk; entry bitstream and attribute-set offsets unchecked | `onecore_bounds_host_test`, `onecore_bounds2_host_test` under ASan/UBSan | Validate header/counts, bound Huffman walk and entry bits, check attribute offsets |
| Morphology | `stem_lookup` wrote one past `ph[PHN]` at full pronunciation length; `ml_push` OOM dereferenced NULL | `onecore_bounds2_host_test` / voice runs | Add terminator slot, bound copies, check pushes |
| Front end | `zf2_main` unseekable INI `ftell()==-1` led to `malloc(0)` and heap overflow | `onecore_bounds_host_test` FIFO `.INI` | Check seek/tell/size/read; fall back cleanly |
| APM | Same `ftell` bug plus unchecked model/question/tree allocations | `onecore_bounds_host_test` FIFO `.APM` | Checked reads, counts, dimensions and allocations |
| DAT | Wrapped chunk size caused infinite loop | `onecore_bounds_host_test` (`0xffffffffffffffd8`) | Compare 64-bit size to remaining bytes; depth and seek checks |
| ZBTAP vocoder IO | Truncated `FEAT`/`PHON`/`PHX`/`PDOM`/`LSFC`/`PCM`/histogram records read past buffer | `onecore_bounds_host_test` ASan heap-overflow repro | Bounded record/matrix/histogram/WAV parsing and allocations |
| Synthetic/vocoder | Missing allocation checks, zero-rate/negative-read guards and unchecked cos table index | ASan/UBSan and voice runs | Added checks and clamped table index |
| Front end | Unchecked `ctab`, POS, suffix/PM tables and unchecked reallocs; `nf <= 0` underflow in `pm_run`; static scratch races in `pron_node`/`u16name` | `onecore_bounds2_host_test`; concurrent runs | Validate tables/indices, check reallocs, guard `nf`, use thread-local scratch |
| Front end | `is_title` read uninitialized `b[0]` for empty input | `onecore_bounds3_host_test` / review | Return early for empty input |
| Front end | `GROW` overwrote pointer on unchecked `realloc`; `z2_insert_word` had no insertion bounds | `onecore_bounds2_host_test` | Checked grow helper and bounds checks |
| FST/CRF/NNM | Loaders trusted network, string-pool, polyphony/CRF and NNM/HEQ offsets/counts; feature-key `strcat` could overflow; `nprec==0` divided by zero | `onecore_bounds3_host_test` ASan/UBSan | Bounds-check sections, offsets, counts, allocations, keys and feature indices |
| Zira wrapper | Could mix David APM with original front end when only one David resource loaded | Voice load review | Require both David resources before mixing |
| OneCore load | Whole APM and DAT files were copied into private memory on every open (cold open ~10–13 ms) | Fresh-process open benchmark, ASan tests | Read-only `mmap` with portable read fallback; `zb_apm_unload` unmaps; DAT padding no longer required |
| FST PM post filter | `sbuf_add` ignored allocation failure; `zf1_post_words`/`zf1_post_sentence` returned success with a partial buffer | `zf1_post_oom_host_test` (realloc fail injection, before/after) | Propagate failure, free partial buffers, return -1 |
| FST/poly loader | Unchecked allocations and corrupt indices could null-deref or read past tables | `zf1_loader_hardening_host_test` ASan/UBSan (2 OOM + 5 corrupt cases) | Check `zf1_pron_set`, rule/word tables, network category/state/arc bounds and allocation failures |
| FST/poly parser (residual) | Runtime parse growth (`ht_grow`/`ht_set`, `list_add`, `new_edge`, `ag_alloc`, `poslist`, `map_list`/`map_add`, tree/result allocations) and CRF template args/acronym temporary allocations leaked or crashed on OOM; corrupt bstate/arc/DLIST/label/trie/weight indices read past tables | `zf1_loader_hardening_host_test` ASan/UBSan/LSan: before fix `net_parse_bstate_oob` heap-buffer-overflow, `net_parse_arc_oob` SEGV, `net_parse_oom_sweep` null store, `poly_crf_zero_labels` SEGV, `poly_crf_trie_oob` heap-buffer-overflow, `poly_crf_oom` 90 bytes/6 allocations leaked; all 13 cases pass after | Transactional growth and OOM propagation through parser; checked rule/B/arc/DLIST/label/trie/weight reads; clean partial CRF args; hardened acronym tokens |
| OneCore SIMD | Noise excitation loops were scalar; output had to stay bit-identical | `zb_noise_simd_host_test` (x86 and qemu AArch64), 20-voice PCM digests | Exact SSE2/NEON signed-multiply/truncating-shift kernel; scalar tail and fallback |
| APM mmap fallback | `zb_apm_map` opened a FIFO once (unblocking the test writer) and then reopened it with `readfile()` after the writer closed, blocking forever | `onecore_bounds_host_test` FIFO `.APM` case hung before; passes after | Return NULL after the first open for non-regular paths; only fall back to `readfile()` for regular files (`engine/zb_apm.c:112`) |
| Eva ARMv7 math | ARMv7 musl `tanhf` differs from glibc 2.39 `tanhf` by 1 ULP on about 0.8% of inputs (3,128 of 400,001 grid values); the scalar Eva fallback called libm `tanhf`, so all four ARMv7 Eva texts differed from x86/AArch64 | `eva_dot_host_test` fixed-bit and random glibc checks; ARMv7 qemu 80/80 matched after fix | `eva_tanhf_scalar()` reproduces glibc `tanhf` rounding without libm (`engine/eva_nn.c:869`), used by the scalar path and SIMD reject paths (`tanh_fwd_to`, `engine/eva_nn.c:1312-1318`) |

### Anna engine

| Area | Bug | Proof / test | Fix |
|---|---|---|---|
| Decoder | Truncated/all-`0xff` packet made `getbits()` read past the 450-byte packet | `anna_decoder_bounds_test` ASan stack overflow | Header/nsf/spill/superframe/position bounds |
| Decoder | Corrupt IDX extradata wrote past `vbm[25]` | `anna_edge_bounds_test` UBSan index 25 | Bound each `vbm` table write |
| PSOLA | `win[0..2*W-1]` wrote past `win[1800]` for legal `W=1778`; `g[]` too small for repeated slow epochs | `anna_voice_bounds_test` ASan stack overflow | Fill only `W` entries, bound `W`, enlarge `g` and check bounds |
| Loaders | `load_apl`/`load_unt`/`load_crt`/`load_lts`/`anna_udt_load` trusted offsets, counts and monotonicity; leaked buffers; negative child indices | `anna_voice_bounds_test`, `anna_edge_bounds_test` | Check offsets/spans/counts/unit indices; clean partial allocations |
| Selection | `candidates()` overflowed selection scratch and signed `INT_MAX - INT_MIN` on corrupt CRT leaf | `anna_voice_bounds_test`, `anna_edge_bounds_test` UBSan | 64-bit range math and bounded scratch |
| Selection | `seg_word` reported allocation failure as success in no-vowel branch | Review | Return error |
| Public API | NULL/negative/out-of-range inputs, `INT_MIN` pause negation, IDX parity/seek overflow, cache growth arithmetic | Bounds tests | Reject bad inputs and use checked arithmetic |
| XML | `x_long` signed overflow on huge values; nesting beyond 64 corrupted state | `anna_edge_bounds_test` UBSan and 70-level nesting | Saturating/clamped conversion and depth tracking past 64 |
| Thread safety | Lazy statics (`g_win`, `vol_gain`, front-end scratch), `anna_have_avx2` data race, pitch table reload leak | Concurrent two-instance PCM hash test; code review | Per-call/thread-local scratch, atomic CPU cache, free on reload |
| LTS | String-table offsets could point outside buffer | `anna_edge_bounds_test` malformed offsets | Validate offsets before use |
| WMAV kernels | `synth16` lags 4–16 and `fir16` did four scalar passes | `anna_wmav_kernel_test` scalar reference sections; x86 and qemu AArch64 | Exact SSE2/NEON four-lane paths (same k order, no contraction) |
| Normalizer | Full 4,145-line review found null reads in `anna_norm_new(NULL)` / `anna_norm_new_w(NULL,0)` and lost trailing special XML fragments after a failed ZIP lookahead consumed the cursor (`TX<silence/>`) | `anna_norm_bounds_test` ASan/UBSan/LSan; four Anna voice digests match baseline | Null checks; restore `fe`/`e`/`fi`/cursor on failed lookahead; no other line-level defect found |

### SAPI 4 and SAPI 5

| Area | Bug | Proof / test | Fix |
|---|---|---|---|
| SAPI 4 tags | Long tag strings/words overflowed caller buffers; tiny buffers left stale data | `sapi4_text_bounds_test` | Enforce bounds and clear buffer on truncation |
| SAPI 4 input | `fe_tags_to_escapes` overflowed heap output with many tag values; read `p[-1]` at start | `sapi4_text_bounds_test` | Growable buffer, bounds checks, allocation guards |
| SAPI 4 CFB | Malformed sector/FAT/DIFAT counts caused huge allocations/UB | `sapi4_cfb_bounds_test` | Strict bounds, cleanup, sector-shift validation and cycle guard |
| SAPI 4 DLL image | Truncated/malformed DLL image read OOB | `sapi4_image_bounds_test` | PE/relocation/section bounds checks |
| SAPI 4 runtime | Empty `vc_stm_read` passed NULL to `memcpy`; stream bounds unchecked | `sapi4_voice_bounds_test` / review | NULL/bounds handling; feature macro for `strdup` |
| SAPI 4 lifecycle | `s4_close` leaked inner buffers and word slots (140th open failed); failed opens leaked and reserved engine slots; double frees | `sapi4_lifecycle_test` + allocation-wrap ASan/LSan (208,364 bytes / 133 allocations leaked before; 140 cycles failed at open 128) | Transactional open/close cleanup across `sapi4tts.c` and SAPI 4 helpers; reuse word/engine slots; no double free |
| SAPI 4 containers | Full hash table infinite loop, `str_dup0` NULL, out-of-range phoneset, line parse OOB | Voice tests | Bounds and allocation fixes |
| SAPI 4 early OOM / unitsel | Shared helpers (`intvec_reserve`, `vecarray_init`, `blob_copy80`, `vc_FindFirstFileA`, `wide_path`, `lex_pron_*`, `user_lex_*`, `fe_*`, `unitsel` recs/cap/lattice/append) could null-deref, leak or return success on OOM; unitsel accepted corrupt indices | `sapi4_oom_hardening_test` ASan/UBSan/LSan: before fix `find_realloc_fail`, `find_second_realloc_fail`, `find_strdup_fail`, `prosody_cap_oob`, `intvec_oom`, `vecarray_init_oom`, `blob_copy_oom`, `lattice_apply_realloc_oom`, `user_lex_null`, `user_lex_builtin_oom`, `user_lex_load_oom`; all 12 pass after | Allocation/index checks, partial-load cleanup, `intvec_reserve` status return; corrected the residual sites that had been mislabeled SAPI 5 (`unitsel.c` is SAPI 4) |
| SAPI 4 voices | `voc_inventory_load`, `alt_parse`, `alt_units_load`, `unit_init`, senone header/tree/lookup and `unitsel` trusted corrupt voice data | `sapi4_voice_bounds_test` ASan/UBSan; 24 random VCE opens | Bounded parsers, checks, leak cleanup, table/index checks |
| SAPI 5 effects | `sam_tts_set_effect` freed old engine before reload; failed reload left NULL engine; huge/negative XML silence | `sapi5_set_effect_test` | Transactional reload; clamp silence; safe allocation failure |
| SAPI 5 voice/synth | `.spd` sections, LSF/FFT/units/codebook/noise bounds and synthesis durations could overflow or read OOB | `sapi5_voice_bounds_test` ASan/UBSan | Section/offset/count checks, duration and epoch guards |
| SAPI 5 front end | Corrupt phone/unit-selection tables; singing-mode nulls; FIR/gain nulls | Review and voice tests | Bounds and NULL guards |

### Benchmarks, CI and docs

* `bench/latency_bench.c` and `bench/zf2_bench.c` documented builds were broken
  (stale symbol, missing sources/pthread/POSIX clock defines); both build and run.
* `bench/report.py` silently accepted repeated-run digest mismatches, kernel-set
  mismatches and malformed/empty TSVs; now fails clearly, with 4 unit tests in
  `bench/test_report.py`.
* `bench/run_engines.sh` rebuilt only when the OneCore binary was missing; now
  checks all four harness binaries.
* `bench/tts_bench.c` stability now includes block count; allocation/failure paths
  close the engine; POSIX clock defines added to bench tools.
* `bench/jvm/PipelineBench.kt` removed a fixed warm-up sleep race and checks long
  text loop failures.
* `.github/workflows/release.yml` now checks out the requested tag on dispatch.
* `.gitignore` ignores Python cache files; `docs/DEVELOPING.md` lists current CI
  jobs, JVM tests and report tests. New native tests are wired into the CI
  workflow.

## Final full-codebase audit (second pass, 2026-12-23)

A second file-by-file pass covered every Kotlin/JNI/audio/install file, all three native
engines and the shared OneCore front end/synth/vocoder/neural code. Every fix below has a
regression test that failed (or sanitizer-aborted) before the change and passes after;
PCM stayed identical on all 20 voices and four texts on x86, AArch64 and ARMv7. New native
regression tests are wired into `.github/workflows/android.yml` under `Test audit regressions`;
the JVM service lifecycle test runs with `bench/jvm/run_service_lifecycle_test.sh`.

### Android, JNI and downloads (final sweep)

| Area | Bug | Proof / test | Fix |
|---|---|---|---|
| CAB extractor | Reserved fields were misread as one byte (`u16le(extra, 2) & 0xff`), so folders/entries with reserved fields were skipped or misaligned; `readSz` treated EOF as a terminator and accepted overlong names | `CabExtractorTest.extractsCabinetWithReservedHeaderFolderAndDataFields`, `rejectsUnterminatedCabinetName` | Read `cbCFHeader`/`cbCFFolder`/`cbCFData`, skip header/folder/file reserved bytes, use `cbCFData` for block stride; throw on unterminated names and cap at 4096 |
| Download | Oversized response was accepted and appended past `expected`; HTTP 206 with a wrong or missing `Content-Range` appended to the wrong offset; both were retried | `DownloadCheckTest.responseLargerThanExpectedFailsInsteadOfWritingExtraBytes`, `wrongContentRangeForResumeIsRejected` | Reject and delete oversized output, require `Content-Range: bytes <existing>-...` on resume, mark both failures fatal (no retry) |
| OneCore install check | `oneCorePackInstalled` checked `.APM` and shared table but not `.INI`, so an incomplete pack counted as installed | `OneCorePackCheckTest.oneCorePackNeedsItsIniBeforeItCountsAsInstalled` | Require the pack's `.INI`; added a `File` overload so the check is testable without Android context |
| JNI text | `jni_text_utf8(NULL)` dereferenced the null string | `PcmStreamTest.encode(null)` | Return `NULL` immediately |
| TTS service lifecycle | If `onDestroy` won the race with `SapiDroidWorkers.acquire`, `publishWorker` returned false and `synthesize()` returned without ending the `SynthesisCallback` | `bench/jvm/ServiceLifecycleTest.kt` (fails before: `errors=0`; passes after: `errors=1`; run with `bench/jvm/run_service_lifecycle_test.sh`) | Retire the worker and call `callback.error()` (logged if the callback throws) before returning |

### Anna (final sweep)

| Area | Bug | Proof / test | Fix |
|---|---|---|---|
| Selection / render | Malformed UNT feature index read past `tab[k]` (`u->f[k]` unchecked); pitch-offset addition overflowed `int`; 32-bit `INT_MIN` pause negation overflowed; null PCM callback dereferenced | `anna_audit_test.c`: `select_feature_bounds`, `pitch_offset_overflow`, null-callback case | Check `u->f[k] < v->dim[k]`, saturate pitch through `long long`, negate pause in 64-bit, reject null callback |
| Loaders / APIs | `load_unt` count multiplication could overflow; null path/data/error/text/output arguments crashed in `anna_lex`, `anna_lts`, `anna_morph`, `anna_norm`, `anna_prosody`, `anna_tts`, `anna_units`, `anna_voice`, `anna_decoded_wmav`; `anna_norm_new` size overflow | `anna_audit_test.c`: `lexicon_lookup_null_out`, `null_and_error_apis`; ASan/UBSan/LSan | Size-overflow checks, null/zero-size/error-buffer guards across the public APIs and loaders |
| Tests/PCM | — | `anna_audit_test` (4 cases), existing Anna tests, Anna digest `dfbf2a7e0e961fd7` / 43,507 samples unchanged | — |

Open Anna items: `wl_new`/`wl_str`/`wl_span`/`wl_words` remain void-returning helpers; the normalizer now records arena allocation failure in `nm->oom` and `anna_norm_sentence` returns `-1` instead of emitting a partial sentence (tested by `norm_oom_test`), so a wider API rewrite is not needed. `wl_words` now NUL-terminates its temporary word copy. Intentional engine quirks were left to preserve PCM.

### SAPI 4 (final sweep)

| Area | Bug | Proof / test | Fix |
|---|---|---|---|
| Voices / containers | Unbounded `wstr_copy` on untrusted voice headers; `scan_phone_line`/`phone_spec_split` wrote past fixed buffers; `phoneset_load` missed a null item and size overflow; `hash_new`/`next_prime` overflowed, `calloc` could be null, rehash OOM lost entries; `mode_info` long strings overflowed | `sapi4_audit_test.c`: `mode_info_long_strings`, `phone_line_overflow`, `hash_oom_and_overflow` | Bounded header copies, bounded split/scan writes, null item handling, 64-bit prime/overflow checks, check `calloc` and keep old hash table intact on OOM |
| Effects / queue / user lexicon | Invalid effect mode > 7, null self/FIR; unchecked queue grow/count overflow; `sprintf` path overflow and `sp[-1]` before start of pronunciation buffer | `sapi4_audit_test.c`: `effect_invalid_mode_and_fir_oom`, `queue_grow_overflow`, `userlex_path_and_pron` | Validate mode/pointers/FIR, checked queue arithmetic, `snprintf` length check, `sp > t` guards |
| Lexer / tags | Long token/abbreviation wrote past buffer; class `0x12` looked one past end; unterminated escape ran past end; tags > 1023 copied stale stack data | `sapi4_audit_test.c`: `lexer_long_and_onepast`, `tag_parse_long` | Clamp token/abbrev lengths, bound lookahead/escape loops, allocate tag wide/ASCII buffers dynamically with cleanup |
| Text / split / synload / CFG | Unchecked allocations and integer overflow in text rewrite; long word/number/name copy overflow; short voice record reads left partial state; null CFG/mode tables | `sapi4_audit_test.c`: `txt_rewrite_oom`, `word_number_name_long`, `voc_init_short_record`; `sapi4_text_bounds_test` | Checked allocation/growth, bounded copies, validate short reads and roll back on failure, null guards in `fe_input`/`vload` |
| Tests/PCM | — | `sapi4_audit_test` (11 cases), existing SAPI 4 tests, all 18 modes and 4 texts match pre-audit digests | — |

Open SAPI 4 items: legacy `txt_tags`/nested-bracket quirks were preserved to keep PCM; some broad early-OOM helpers in the legacy front end still return void or have callers that ignore failure, so propagating them would need a wide API rewrite and they remain open. Pre-existing UBSan alignment reports on packed voice structures and trusted DLL tables remain. `sapi4_audit_test` and `sapi4_oom_hardening_test` run under ASan/UBSan/LSan.

### SAPI 5 (final sweep)

| Area | Bug | Proof / test | Fix |
|---|---|---|---|
| Lexicon / LTS | Malformed compressed lexicon Huffman tables/strings read past bounds; LTS tree walk and distribution offsets were unchecked; `fseek`/`ftell` errors ignored | `sapi5_audit_test.c` (malformed lexicon/LTS cases) | Validate symbol/node sizes, bound decode loops and string counts, validate tree/distribution/offset walks, check seek/tell |
| Synth and front end | `n_knots` was validated after indexed loops; `noise_pos` addition could overflow; signed `silph` made negative shifts/bit indices in `tree_leaf`; null voice path and error-buffer guards | `sapi5_audit_test.c` (`n_knots` rollback); `sapi5_front_audit_test.c` (`silph` negative shift); `sapi5_voice_bounds_test` | Validate `n_knots` before loops, use 64-bit noise position, compute bounded left/right offsets and check `half`/`rb` indices, null/error guards |
| FX / normalizer / POS / morph | Null `fx`/input/lookup args, null normalizer inputs/outputs, null POS node/entry/lexicon inputs, null word/out; null error buffer in `tts_finish` | `sapi5_audit_test.c` null-API checks | Null and range guards across `sam4fx`, `sam_norm`, `sam_pos`, `sam_morph`, `sam_tts` |
| Tests/PCM | — | `sapi5_audit_test`, `sapi5_front_audit_test`, existing SAPI 5 tests; Sam/Mike/Mary 4 texts 12/12 digests unchanged | — |

Open SAPI 5 items: `wl_*` helpers remain void-returning; `sam_norm` now records allocation failure in `nm->oom` and `sam_norm_next` returns `-1` (tested by `norm_oom_test`). `h_zip` compression/decompression quirk is intentional and preserved. Test suite runs under ASan/UBSan.

### OneCore front end (final sweep)

| Area | Bug | Proof / test | Fix |
|---|---|---|---|
| CART (`zf1_lts`) | Loader trusted symbol tables, question definitions and tree sections; `tree_walk`/`beam_step` could loop or read past leaves; shared static `cbuf` made concurrent calls race | `zf_audit_test.c`: `cart_truncated`, `cart_concurrent`; ASan/UBSan | Validate symbol tables/sections/trees, bound tree walk and leaf indices, per-call stack `cbuf`, guard `sym_len` |
| Word breaker (`zf1_wb`) | Malformed trie headers/varints/child offsets read past blob or looped; decoder lacked bounds | `zf_audit_test.c`: `wb_truncated`; ASan/UBSan | Validate trie bounds, threshold tables, node/varint decoding and match loops |
| Pron / XML / TN / modules | Pronunciation table indices unchecked and `zf1_word_setpron` OOM; XML integer overflow and node-text OOM; TN segment realloc OOM; shared static `seg[16]` race; CRF null error buffer; FST malloc/`add_edge` realloc unchecked | `zf_audit_test.c`: `pron_tables`, `word_setpron_oom`, `frag_xml_overflow`, `frag_oom`, `tn_segment_oom`, `events_oom`, `evacrf_null_err`, `netres_oom`, `sapi_pron_concurrent` | Bounds/allocation/index checks, OOM propagation, thread-local/per-call scratch, null-safe error helpers |
| Tests/PCM | — | `zf_audit_test` (12 cases), existing OneCore front-end tests, 13 OneCore voices x 4 texts 52/52 digests unchanged | — |

Open front-end items: generated data tables were scanned and validated at load rather than redesigned. The `zf1_fst.c` `add_edge` OOM guard now has a direct failing-before/passing-after test (`net_parse_add_edge_oom`).

### OneCore synth / vocoder / neural (final sweep)

| Area | Bug | Proof / test | Fix |
|---|---|---|---|
| APM / vocoder config | Header rates/bits/shifts, `nwin`/window width and LSF stream dimension were unchecked; INI `LsfSharpen` intervals/iterations could index past gap tables; null excitation mark | `onecore_audit_test.c` (malformed APM/INI cases); `onecore_audit_oom_test.c` | Validate rate 8000-48000, bits 16, shift 1-480, window/count/dimension limits; clamp sharpen intervals 0-5 and iterations 0-64; null mark guard |
| WAV / wave / Sonic / synth | WAV write errors ignored; `put`/`realloc` OOM turned into partial output; Sonic write/flush errors ignored; synth iterators ignored negative `nout`; excitation mark OOM returned success | `onecore_audit_test.c` WAV error test; `onecore_audit_oom_test.c` (Sonic/Wave/excitation allocation failures); ASan/UBSan/LSan | Check every write/realloc, propagate errors through int-return Sonic API and wave/synth loops, zero excitation on mark OOM and stop chunking |
| Eva loader/neural | Malformed NNM stream offsets/dimensions and model null path/error buffer; `eva_synth` ignored negative wave output; null debug handle | `onecore_audit_test.c`, existing `eva_dot_host_test`; 13 voices x 3 texts 39/39 digests unchanged | Validate NNM stream bounds/equal dims, null/error guards, stop on negative output |
| Tests/PCM | — | Existing OneCore tests plus new audit/OOM tests pass; OneCore PCM unchanged on all 4 texts | — |

Open synth/vocoder items: the previously listed trace-buffer allocations in `zb_synth_int.c`, `zb_synth.c` and `eva_voice.c` are now checked before any PCM output (failure frees partial temporaries and returns `-1`), and `ziraprobe` rejects counts above 100,000 in `zb_io.c` (covered by `onecore_audit_test`).

### Note on audit timing

The audit's validation checks added a small measured cost on small voices (paired 7-rep
`ROUNDS=15` medians: David total 2.539 -> 2.600 ms, Eva 14.305 -> 14.309 ms; see
`bench/BENCHMARKS.md`). PCM is identical. In the final pass the safe Anna selection
feature-row hoist measured a win on host and both qemu targets and was kept; CART
symbol-length precompute, the `sharpen_pass` branch split and the `zb_state_gauss` bulk
copy did not measure a win and were dropped (details in `bench/BENCHMARKS.md`).

## Final hardening and release pass (2026-12-23)

All items below were rebuilt and re-verified on the final tree. PCM stayed identical
(`samples`, per-call `digest` and `all_digest`) for 20 voices x 4 texts = **80/80 on
x86_64, 80/80 on AArch64 qemu and 80/80 on ARMv7 qemu**.

| Area | Change | Test / proof |
|---|---|---|
| Anna normalizer OOM | `nm->oom` is set on arena allocation failure, reset per sentence and checked before returning a sentence; `wl_words` NUL-terminates its temporary copy | `norm_oom_test` (allocation-failure sweep, ASan/UBSan/LSan) |
| SAPI 5 normalizer OOM | `nm->oom` is set on arena/pnode allocation failure, reset per sentence and checked before returning a sentence; `wl_words` NUL-terminates | `norm_oom_test` (allocation-failure sweep, ASan/UBSan/LSan) |
| SAPI 4 helpers | `text_sentences` overflow/NULL/free handling; `words_feed` transactional buffer allocation returns `0x70` on OOM; `tapes_copy` allocates all five output buffers before NULLing outputs; `phrase_init` checks NULL sources, `phone_pos` and `s1`; `words_phrase` checks event/mark/phrase allocation; `words_open` rejects negative slots and rolls back a failed `WordInput`; `fe_entries_init`/`fe_setup`/`fe_entry_new` handle allocation failure; `fe_text_input` checks conversions and `phonemes_to_names` checks calloc; `cfg_load`/`mode_table_add` check allocation and roll back | `sapi4_oom_hardening_test`: new `fe_entries_init_oom` and `phrase_init_phone_pos_oom`, plus the existing 12 cases and `sapi4_audit_test`, all under ASan/UBSan/LSan |
| OneCore trace buffers | `zb_synth.c`, `zb_synth_int.c` and `eva_voice.c` allocate all trace buffers before PCM output, free partial temporaries and return `-1` on failure; trace pointers are not left dangling | Final build and ASan/UBSan host tests; trace failure path has no dedicated test |
| `ziraprobe` bound | `zb_load_ziraprobe` rejects `cnt < 0 || cnt > 100000` | `onecore_audit_test` new `ziraprobe` count case |
| FST `add_edge` OOM | Direct test builds a kind=2 network (1,200 arcs) and injects a failure on the second 8192-byte realloc (`htused` in `add_edge`); without the guard ASan reports a SEGV write in `add_edge` (line 644, rc=1); with the guard it passes | `zf1_loader_hardening_host_test`: `net_parse_add_edge_oom` |

Residual wider-API work: SAPI 4 legacy void-returning/ignored-return OOM helpers need a
wider signature/caller rewrite and stay open (see SAPI 4 open items above).

## Open items (not fixed; reasons)

* **OneCore FST scatter pool**: built as a compile option and measured on this 2-vCPU VM;
  two threads were slower than scalar (avg 4.66/4.81/4.45 ms vs 4.03/4.03/4.13 ms per open,
  100 opens; PCM David digest `3e7398a9456c3545` unchanged). Rejected and reverted; a real
  >2-core device was not available to test.
* **SAPI 4 remaining notes**: shared voice/lexicon data and the DLL image are intentionally
  process-lifetime; UBSan reports pre-existing packed/misaligned SAPI 4 structures on voice
  loads. Early-OOM helpers and unitsel residual sites are fixed.
* **Sapple / device verification**: Sapple cache hash logic is covered by a local JUnit test
  with stubs; the full Gradle test, APK build and bionic `libm` edge cases were not run.
* **Untested safe avenues**: scatter pool on real >2-core hardware (lost on 2 vCPUs);
  device timing (binder/AudioTrack/NDK/APK) and bionic `libm` edge cases remain untested.
  A smaller David first block is not safe without changing PCM (see rejected below).
* **Rejected (measured / proof)**: linked-list FST adjacency (saves scatter but adds ~1 MB
  per voice and slows FST matching/ttfp); two-pass arc parse (+~1.1 ms); branchless varint
  decode (slower than branchy); scatter pool on 2 vCPUs (slower, see above); SAPI 4
  `dsp_allpole` and SAPI 5 `lpc_filter` (each tap rounds to float in order, so samples/taps
  cannot be lane-parallel); Anna lags 1–3 and OneCore/David all-pole recurrence (serial
  rounding dependency; only fixed-order unrolling is safe); Android per-chunk
  `setRate`/`setPitch`/`toByteArray` setup (handles already cached; no measurable gain);
  Eva recurrent row split across two threads (slower: 2000-frame forward median
  130.9 -> 153.9 us/frame; full benchmark ttfp 11.105 -> 16.439 ms, total
  14.306 -> 19.657 ms; PCM same); Eva state pointer swap (ttfp 10.929 -> 11.049 ms,
  total 14.156 -> 14.264 ms); Eva per-utterance scratch reuse (ttfp 10.935 -> 10.936 ms,
  total 14.144 -> 14.160 ms); David flat MLPG state-chain copy (ttfp 0.818 -> 0.892 ms,
  total 2.798 -> 2.876 ms); David tree bounds hoisting (ttfp 0.795 -> 0.797 ms, cold
  total 3.027 -> 2.996 ms, noise); David question-result cache (ttfp 0.802 -> 0.798 ms,
  total 2.549 -> 2.539 ms, noise plus allocations); David MLPG stack scratch (ttfp
  0.796 -> 0.799 ms, total 2.540 -> 2.536 ms, noise); David first block of one phone
  (PCM changed, digest 3e7398a9456c3545 -> 97f6414c48b4dcad, because wave-stage block
  grouping affects redistribution/smoothing). Kept: Eva V-row compaction (ttfp
  11.442 -> 11.073 ms, total 14.659 -> 14.325 ms, PCM same) and David exact-order 24-tap
  unroll plus float softclip fast path (final ttfp 0.808 -> 0.795 ms, total
  2.904 -> 2.539 ms, PCM same).

## Rerun

```sh
# Native host tests (canonical commands are in .github/workflows/android.yml).
sh /tmp/run_native_tests.sh                 # local helper; CI lists every test
python3 bench/test_report.py

# Build, benchmark and check PCM/digests.
BENCH_OUT=/tmp/sapidroid-bench sh bench/build_engines.sh
BIN_DIR=/tmp/sapidroid-bench ROUNDS=15 sh bench/run_engines.sh

# Cross-check AArch64 NEON correctness under qemu-user.
sh /tmp/build_arm_all.sh
python3 /tmp/check_arm_digests4.py
```

See `bench/BENCHMARKS.md` for the final baseline-vs-current tables, cold/open
numbers, ARM notes and full rerun commands.
