# Bug audit and cleanup log

Audit date: 2026-12-23. Scope: every tracked source, test, build and documentation
file. The audit used parallel file-by-file reviews, ASan/UBSan runs, randomized
corrupt-input tests, a scalar-vs-SIMD kernel test, and the existing native and JVM
test suites. PCM digests stayed identical on all 20 voices and four texts on x86
and on AArch64 under qemu-user.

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
| TTS service | Warm-up/load thread could publish a worker after `onDestroy`, leaking a bound process | Lifecycle review / compile check | Locked `publishWorker` / `takeWorkerOnDestroy`; retire late workers |
| TTS service | `onDestroy` could block the main thread up to 5 s | Lifecycle review | Retire worker and close fallback on a daemon thread |
| Fallback TTS | Candidate construction/init exception could leak candidates or abort fallback | Review | Log and continue to the next engine; close candidates on failure; catch binder `stop`/`close` errors |
| Default voice cache | Storage migration could leave a cached `null` default voice | `VoiceDataCheckTest` / review | `VoiceCatalog.invalidateSavedCache()` after migration |
| Profiler | Partial row leaked into snapshot; `prof_mark_speak_start` read start time unlocked | Profile-build `PcmStreamTest` truncation test | Terminate at last full row; use the table lock |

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

### SAPI 4 and SAPI 5

| Area | Bug | Proof / test | Fix |
|---|---|---|---|
| SAPI 4 tags | Long tag strings/words overflowed caller buffers; tiny buffers left stale data | `sapi4_text_bounds_test` | Enforce bounds and clear buffer on truncation |
| SAPI 4 input | `fe_tags_to_escapes` overflowed heap output with many tag values; read `p[-1]` at start | `sapi4_text_bounds_test` | Growable buffer, bounds checks, allocation guards |
| SAPI 4 CFB | Malformed sector/FAT/DIFAT counts caused huge allocations/UB | `sapi4_cfb_bounds_test` | Strict bounds, cleanup, sector-shift validation and cycle guard |
| SAPI 4 DLL image | Truncated/malformed DLL image read OOB | `sapi4_image_bounds_test` | PE/relocation/section bounds checks |
| SAPI 4 runtime | Empty `vc_stm_read` passed NULL to `memcpy`; stream bounds unchecked | `sapi4_voice_bounds_test` / review | NULL/bounds handling; feature macro for `strdup` |
| SAPI 4 containers | Full hash table infinite loop, `str_dup0` NULL, out-of-range phoneset, line parse OOB | Voice tests | Bounds and allocation fixes |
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

## Open items (not fixed; reasons)

* **SAPI 4 teardown leaks**: `s4_close` keeps inner buffers; `s4_open` failure
  paths can leak stage objects and reserve an engine slot. Fixing them needs more
  decompiled teardown work. The random-tree test allocates successful trees that
  have no public free; run it with `ASAN_OPTIONS=detect_leaks=0`.
* **SAPI 4 remaining hardening**: some hook-build `alt_parse` callers use the old
  signature; further corrupt-stream hardening in `vload.c`/`senone.c` is possible.
* **SAPI 5 `unitsel.c`**: residual unchecked allocation/index sites were not all
  converted; the main synthesis paths are covered.
* **OneCore residual OOM/corrupt-index paths**: large helpers in `zf1_fst.c`
  (hash/map/poslist growth), `zf1_poly.c` (`op_eval`/rule tables) and `zf1_ss.c`
  are not exhaustively hardened; `zf1_post.c` `sbuf_add` still ignores an
  allocation failure without crashing. `zf1_fstpm.c` property recursion is bounded
  but not depth-limited in all callers.
* **Anna `anna_norm.c`**: 4,100 lines were reviewed by risky-area inspection and
  3,000-input ASan fuzzing, not a full manual line review. Some loader error paths
  call `snprintf(err, errlen, ...)` without guarding `err == NULL` if that matters
  to embedders. TLS uses `_Thread_local`/`__thread`; Windows build portability
  should be confirmed if Windows is still supported.
* **Anna kernel tests**: `anna_wmav_kernel_test.c` directly checks log/cos/pow/exp;
  LSP-to-LPC and spectral post-filter are covered by PCM digests.
* **Benchmark stage digest**: `bench/latency_bench.c` reuses advanced voice state,
  so its stage digest differs from the real-call digest; timings are valid, the
  digest is not comparable. The full 43-kernel `bench/run.sh` was not run because
  it needs the original tree.
* **Android lifecycle**: download threads in `MainActivity`/`OneCoreVoicesActivity`
  can still hold the Activity and post after finish; `onResume`/`onDestroy` still do
  small main-thread file work; cached Sapple IPA checks size, not SHA. These need
  a device/emulator or Android toolchain to verify safely.
* **Not run here**: Android SDK/NDK/Gradle APK build, instrumentation tests,
  native phone ARM timing, ARMv7 runtime (no qemu-arm), bionic `libm` edge cases,
  and TSan (sandbox cannot map memory). ARMv5/scalar and ARMv7+NEON builds compile.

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
