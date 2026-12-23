# SapiDroid latency benchmarks

Measured 2026-12-22 and re-verified 2026-12-23 on the Linux cloud sandbox (x86_64, shared 2-vCPU, AVX2/SSE4.1 present,
`cc` = GCC 13). The goal is the shortest time to first speech without changing any
synthesized sample. AArch64 NEON code was cross-compiled with `aarch64-linux-musl-gcc`
11.2.1 (`-O3 -ffp-contract=off -fno-fast-math`) and checked under `qemu-aarch64-static`
7.2.0; that verifies PCM equality, not phone speed.

## What was measured, and where

* **Native engines** (`SAPI 4`, `SAPI 5`, `Anna`, `OneCore` HMM/synthetic/neural voices):
  the real engine C sources from this repository, compiled into `bench/tts_bench.c` and
  driven with real voice data. This measures the same engine code the APK runs, including
  synthesis, vocoding, resampling and waveform stages, up to the first PCM callback and
  through the last PCM callback. It does not include Android binder IPC or `AudioTrack`
  setup.
* **Android TTS pipeline** (`SapiDroidService`, `SapiDroidWorkerService`, `StreamingText`,
  `SpeechRates`, `PcmSink`): the real Kotlin sources, compiled and run on a desktop JVM
  with the Android boundary faked (`bench/jvm/stubs`: `Service`, `TextToSpeechService`,
  `SynthesisCallback`, `IBinder`, `Log`, fake native engines that deliver 49,120 samples in
  2,048-sample blocks immediately). This measures service -> worker hand-off, worker audio
  queue, pull chunking, callbacks and text chunking with **zero engine cost**. It does not
  measure real cross-process binder copies or real `AudioTrack` creation; those need a
  device.
* **Not measured here:** real Android device/emulator latency, real binder round trips,
  real `AudioTrack` start cost, ARM/NEON speed on a phone, and the APK/NDK build (no
  Android SDK/NDK/Gradle in this sandbox). Cross-compilation and qemu-user prove the
  AArch64 NEON paths produce the same PCM bytes; they do not measure native ARM timing.

Voice data is Microsoft's user-supplied data and is **not in this repository**. This run
used the extracted folders under `/tmp/sd-voices`:

| Variable | Folder contents |
|---|---|
| `TTS_BENCH_SAPI4_DIR` | `msttssyn.dll`, `*.vce`, `*.cfg` |
| `TTS_BENCH_SAPI5_DIR` | `Sam.spd`, `Sam.sdf`, `Mike.*`, `Mary.*`, `LTTS1033.LXA`, `r1033tts.LXA` |
| `TTS_BENCH_ANNA_DIR` | `M1033DSK.*` |
| `TTS_BENCH_ONECORE_DIR` | `M1033<Voice>.APM/.INI`, `MSTTSLocEnUS.dat`, neural `.nnm/.tdat/.heq` etc. |

## Method

* Fixed text: `"Hello, this is a latency test."`
* `tts_bench` opens the voice once (`open_ms`), does 3 warm-up utterances, then `ROUNDS=15`
  measured utterances. It reports median and p95 of:
  * `ttfp`: call -> first PCM callback (time to first speech),
  * `total`: call -> last PCM callback.
  * `cold_ttfp` / `cold_total`: first utterance immediately after the voice is opened
    (before the warm-up calls), so file/decode/model caches are cold.
* Baseline was built from `git archive HEAD` before these optimisation commits, with the
  **same** harness and compiler flags. Raw JSON per voice is written by `run_engines.sh`.
* To reduce shared-VM clock/load noise, the table is the median of **3 interleaved
  baseline/final repetitions** (each repetition itself a 15-round median). Sub-millisecond
  values still move about ±5%. Sarah and Matilda run their feed-forward rows on two worker
  threads; on this shared 2-vCPU VM their timings are bimodal (final ttfp about 4.5–7.2 ms
  depending on whether both threads get a CPU; the median table is the conservative value).
* **Cross-architecture check:** the four engines were cross-compiled static for AArch64
  (musl) with the same flags and run under `qemu-aarch64-static`. For all **20 voices x 4
  texts = 80 runs**, ARM NEON produced the same sample count and PCM digest as the x86
  baseline/current build. SAPI 4 was compared against an x86 musl build because one SAPI 4
  text differs between glibc and musl `libm` (see below); SAPI 5, Anna and OneCore matched
  the glibc baseline/current directly. The same 80 cases were also cross-compiled static for
  ARMv7 (`arm-linux-musleabihf-gcc`, `-march=armv7-a -mfpu=neon -mfloat-abi=hard`) and run
  under `qemu-arm-static` 7.2.0: 76/80 match; the four OneCore Eva texts differ on ARMv7 at
  baseline too (details below).
* `tts_bench` records an FNV-1a digest of every utterance's PCM and `all_digest` over the
  whole call sequence. SAPI 4 and SAPI 5 use a continuing RNG, so their per-call digest
  changes between calls by design (`stable=false`); baseline and final match per call and
  over the sequence.

## Baseline vs final — native engines

| Engine | Voice | Baseline ttfp (ms) | Final ttfp (ms) | Speed-up | Baseline total (ms) | Final total (ms) | Baseline cold ttfp (ms) | Final cold ttfp (ms) | Baseline cold total (ms) | Final cold total (ms) | PCM identical |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|:---:|
| SAPI 4 | Sam | 1.057 | 0.943 | **1.12x** | 3.776 | 3.525 | 1.286 | 1.039 | 4.165 | 3.655 | yes |
| SAPI 4 | Mike | 1.104 | 0.946 | **1.17x** | 4.314 | 3.869 | 1.187 | 1.063 | 4.329 | 4.057 | yes |
| SAPI 4 | Mary | 1.041 | 0.949 | **1.10x** | 3.983 | 3.814 | 1.104 | 1.070 | 4.097 | 4.060 | yes |
| SAPI 5 | Sam | 0.294 | 0.220 | **1.34x** | 2.562 | 1.930 | 0.364 | 0.420 | 2.690 | 2.955 | yes |
| SAPI 5 | Mike | 0.765 | 0.492 | **1.55x** | 2.814 | 1.802 | 0.931 | 0.988 | 3.098 | 3.337 | yes |
| SAPI 5 | Mary | 0.738 | 0.448 | **1.65x** | 2.599 | 1.652 | 0.933 | 0.970 | 2.851 | 3.052 | yes |
| Anna | Anna | 1.897 | 0.536 | **3.54x** | 15.168 | 2.062 | 2.345 | 1.962 | 15.801 | 12.065 | yes |
| OneCore | David | 0.814 | 0.813 | **1.00x** | 2.913 | 2.806 | 1.215 | 1.177 | 3.401 | 3.231 | yes |
| OneCore (synthetic) | Zira | 3.627 | 0.941 | **3.85x** | 3.742 | 3.408 | 4.086 | 1.276 | 4.201 | 3.810 | yes |
| OneCore (synthetic) | Mark | 3.640 | 0.927 | **3.93x** | 3.751 | 3.432 | 4.061 | 1.265 | 4.171 | 3.812 | yes |
| OneCore (neural) | Eva | 40.153 | 10.975 | **3.66x** | 40.253 | 14.196 | 40.531 | 11.450 | 40.628 | 14.687 | yes |
| OneCore (neural) | Sarah | 18.577 | 7.020 | **2.65x** | 18.700 | 10.420 | 18.893 | 7.591 | 19.014 | 11.109 | yes |
| OneCore (neural) | Matilda | 16.475 | 7.351 | **2.24x** | 16.592 | 9.560 | 16.897 | 7.902 | 17.016 | 10.115 | yes |
| OneCore (synthetic) | George | 3.852 | 0.939 | **4.10x** | 3.970 | 3.620 | 4.330 | 1.288 | 4.447 | 4.031 | yes |
| OneCore (synthetic) | Susan | 4.063 | 1.001 | **4.06x** | 4.196 | 3.835 | 4.555 | 1.338 | 4.686 | 4.248 | yes |
| OneCore | Hazel | 0.895 | 0.889 | **1.01x** | 3.101 | 2.994 | 1.255 | 1.214 | 3.573 | 3.389 | yes |
| OneCore | James | 0.822 | 0.817 | **1.01x** | 2.934 | 2.817 | 1.184 | 1.154 | 3.375 | 3.212 | yes |
| OneCore | Linda | 0.817 | 0.814 | **1.00x** | 2.827 | 2.720 | 1.173 | 1.172 | 3.238 | 3.148 | yes |
| OneCore | Richard | 0.789 | 0.789 | **1.00x** | 2.761 | 2.660 | 1.132 | 1.129 | 3.163 | 3.066 | yes |
| OneCore | Catherine | 0.847 | 0.869 | **0.97x** | 2.937 | 2.914 | 1.192 | 1.182 | 3.358 | 3.231 | yes |

David/Hazel/James/Linda/Richard/Catherine paths are HMM/synthetic engines that were mostly
unchanged (AVX2 LSP-to-LPC and byte-sized mark buffers gave a small total-time gain). Zira,
Mark, George and Susan use the same integer vocoder; their total time includes the new
AVX2 integer all-pole filter, and their first audio comes from streaming the first block.

### Fidelity proof (native)

For all 20 voices, baseline and current produced the same sample count, the same
per-utterance PCM digest and the same `all_digest` over the benchmark sequence. In
addition, **20 voices x 4 different texts = 80 runs** (short sentence, pangram, an ARM
sentence, and a sentence with an abbreviation, money and a date) were compared: baseline,
x86 current and AArch64 NEON all had identical sample counts and digests. The only
non-ARM difference found was SAPI 4 `Mike` on the pangram containing `123`: glibc and musl
`libm` round one math step differently. The AArch64 musl build and an x86 musl build
produce the identical digest (`5db2c6d008b2a947`) for that case; this is a libc math
difference, not a NEON difference. Android uses bionic `libm`, so SAPI 4 libm-dependent
samples should be checked on a device.

Exact-math helpers added this turn were also checked directly against libm:
* AVX2 `tanh` vs glibc 2.39: 21,119,195 random/edge values, 0 bit mismatches.
* AVX2 `expf` vs glibc 2.39: 15,984,415 random/edge values, 0 bit mismatches.
* SSE2 `cvtsd2si` vs x87 `fistp` rounding reference: 10,000,000 values, 0 mismatches.
* AVX2 `lsp2lpc` vs scalar: 20,000 random vectors for every even order 2..40, 0 mismatches.

## Android pipeline (JVM, fake native engines)

Baseline was already close to zero cost; no Kotlin logic change was kept because nothing
measured was worth changing. Latest run of `bench/jvm/run_jvm_bench.sh` (100 measured
utterances after warm-ups; this metric varies with JVM startup):

| Metric | Value |
|---|---:|
| Text in -> `callback.start()` median (ms) | 0.116 |
| Text in -> first `audioAvailable()` median (ms) | 0.118 |
| Text in -> first `audioAvailable()` p95 (ms) | 0.186 |
| Text in -> `done()` median (ms) | 0.197 |
| 800+ char text, 12 chunks, `forEachChunk` median (µs) | 11.57 |

The Kotlin layer (text chunking, worker queue, pull chunking, callbacks) adds about
**0.12 ms** to first audio with an instant engine. It is not the bottleneck; on a device,
real binder IPC and `AudioTrack` start are additional platform costs that cannot be
measured in this sandbox.

## ARM NEON, Eva threading and cold start

### What is now used on ARM

* **Runtime dispatch is unchanged:** x86 keeps SSE2/AVX2 with CPUID checks; AArch64 uses
  NEON (`__aarch64__ && __ARM_NEON` / `EVA_HAVE_NEON_A64`); all other ARM targets and
  NEON-disabled builds keep the scalar fallback. AVX2/SSE2 never leaks into ARM builds.
* **`engine/eva_nn.c`:** NEON int8 quantise (min/max, scale, pack), four-row int8 matvec,
  int16 quantise, four-row int16 batch matvec, exact float `tanh` and `expf`/sigmoid
  (same double-polynomial/table algorithm and per-lane fallback as the AVX2 path), and
  elementwise LSTM gate/cell loops. Integer sums use identical wrap-around and independent
  lanes, so no rounding order changes.
* **`engine/zb_vocoder.c`:** NEON two-lane double LSP-to-LPC recurrence, preserving each
  tap's multiply/add order.
* **`engine/zb_vocoder_int.c`:** NEON four-tap int64 all-pole filter sum (exact integer
  sum, no overflow; source state order unchanged), plus exact NEON/SSE2 integer excitation
  noise (`iexc_noise_add`, `zb_noise_simd_host_test` random vector check).
* **`engine/zb_vocoder.c`:** exact SSE2/NEON noise loops in `excitation` and
  `excitation_mbe` (plus two-lane double voiced-noise accumulation in `excitation_mbe`).
  PCM matched baseline for David, Eva, Sarah and Matilda.
* **`app/src/main/cpp/anna/anna_dec_wmav.c`:** NEON `logf`/`cosf`/`powf`/`expf` bin
  helpers, LSP-to-LPC and spectral post-filter with scalar fallback for mismatch/edge lanes,
  and exact SSE2/NEON four-lane `synth16` (lags 4..16) and `fir16` kernels (lags 1..3 stay
  scalar; `anna_wmav_kernel_test` checks both against scalar references on x86 and qemu
  AArch64). `anna_decoder_open` reads the whole IDX block in one allocation/fread (Anna
  open median ~6.44 -> ~5.67 ms).
* **Serial loops left scalar (proof-based rejection):** OneCore `zb_synth_int.c` / David
  `eva_voice.c` synthesis all-pole recurrences have a rounding dependency from each sample
  to the next; SAPI 4 `dsp_allpole` and SAPI 5 `lpc_filter` round every tap to float in a
  fixed serial order; Anna lags 1..3 are similarly serial. Lanes cannot be packed without
  changing rounding, so these stay scalar. Eva recurrent LSTM layers remain sequential and
  single-threaded (see below); feed-forward pool is persistent.
* **Android build:** `app/src/main/cpp/CMakeLists.txt` already had `-O3 -fno-math-errno
  -ffp-contract=off -fno-fast-math -fno-finite-math-only`; added explicit per-ABI
  `-march=armv8-a+simd` for `arm64-v8a` and `-march=armv7-a` for `armeabi-v7a` (no forced
  NEON on armv7). `app/build.gradle.kts` has NDK 28.0.13004108, `arm64-v8a` and
  `armeabi-v7a` ABI filters and split APKs. No flag disables the arm64 NEON path. The APK
  itself was not built here (no SDK/NDK/Gradle); that remains a device/CI check.

### Eva weight layout and threading

Eva's TDAT weights are already stored as contiguous row-major rows per output neuron. The
SIMD paths read each weight row sequentially once per batch group, so reordering into a
column-major/gathered layout would add gathers and break the existing row addressing with
no cache benefit; no layout change was kept. Eva's recurrent LSTM layers remain sequential
(each step depends on the previous hidden state) and still stream the ~0.65 MB V matrix per
step; splitting or compressing that stream safely needs an exact arithmetic design and is
left as future work.

Sarah and Matilda are feed-forward and use the batched path. `engine/eva_nn.c` now has a
persistent per-engine worker pool (`EvaPool`) created in `eva_net_load` for feed-forward
nets, with one set of scratch buffers per worker/main thread reused across utterances
(no `pthread_create` or scratch `malloc` per utterance in the normal pooled path). The
pool is destroyed in `eva_net_free`; fallback allocation failure still runs rows on the
calling thread. Pooled and non-pooled outputs are bit-identical (each row is independent).

### Cold first utterance and open (host x86, median of 3 interleaved runs)

`zf1_fstpm.c` parses arc varints directly and counts CSR histogram entries during parsing;
the isolated 200-open loop improved by only ~0.07 ms/open, so OneCore open (~10-12 ms) is
dominated by file I/O and other table setup and shows only a small noisy change. The larger
cold-start cuts remain Anna's bulk IDX read and the already-committed Anna/OneCore streaming
work below. Device-side cold start also includes APK/app startup, `AudioTrack`, and binder
costs not present here.

| Engine | Voice | Open baseline (ms) | Open current (ms) | Cold ttfp baseline (ms) | Cold ttfp current (ms) | Cold total baseline (ms) | Cold total current (ms) |
|---|---|---:|---:|---:|---:|---:|---:|
| SAPI 4 | Sam | 3.74 | 3.41 | 1.29 | 1.04 | 4.17 | 3.65 |
| SAPI 4 | Mike | 6.64 | 3.79 | 1.19 | 1.06 | 4.33 | 4.06 |
| SAPI 4 | Mary | 3.66 | 3.94 | 1.10 | 1.07 | 4.10 | 4.06 |
| SAPI 5 | Sam | 1.13 | 1.22 | 0.36 | 0.42 | 2.69 | 2.96 |
| SAPI 5 | Mike | 1.41 | 1.33 | 0.93 | 0.99 | 3.10 | 3.34 |
| SAPI 5 | Mary | 1.44 | 1.39 | 0.93 | 0.97 | 2.85 | 3.05 |
| Anna | Anna | 9.11 | 5.75 | 2.35 | 1.96 | 15.80 | 12.06 |
| OneCore | David | 13.48 | 12.95 | 1.22 | 1.18 | 3.40 | 3.23 |
| OneCore (synthetic) | Zira | 11.22 | 10.37 | 4.09 | 1.28 | 4.20 | 3.81 |
| OneCore (synthetic) | Mark | 10.96 | 10.26 | 4.06 | 1.26 | 4.17 | 3.81 |
| OneCore (neural) | Eva | 10.68 | 9.87 | 40.53 | 11.45 | 40.63 | 14.69 |
| OneCore (neural) | Sarah | 10.25 | 9.95 | 18.89 | 7.59 | 19.01 | 11.11 |
| OneCore (neural) | Matilda | 10.32 | 9.71 | 16.90 | 7.90 | 17.02 | 10.12 |
| OneCore (synthetic) | George | 10.80 | 9.91 | 4.33 | 1.29 | 4.45 | 4.03 |
| OneCore (synthetic) | Susan | 10.94 | 10.02 | 4.55 | 1.34 | 4.69 | 4.25 |
| OneCore | Hazel | 11.89 | 10.99 | 1.25 | 1.21 | 3.57 | 3.39 |
| OneCore | James | 11.74 | 12.36 | 1.18 | 1.15 | 3.38 | 3.21 |
| OneCore | Linda | 12.37 | 11.73 | 1.17 | 1.17 | 3.24 | 3.15 |
| OneCore | Richard | 12.04 | 11.09 | 1.13 | 1.13 | 3.16 | 3.07 |
| OneCore | Catherine | 11.68 | 11.04 | 1.19 | 1.18 | 3.36 | 3.23 |

### Cross-build and ARM verification limits

* AArch64 cross build: `aarch64-linux-musl-gcc` 11.2.1, static `-O3 -ffp-contract=off
  -fno-fast-math -fno-finite-math-only`, all four engine harness binaries built and run
  under `qemu-aarch64-static` 7.2.0.
* ARMv7 check: `arm-linux-musleabihf-gcc` 11.2.1 built all four engine harnesses static
  with `-march=armv7-a -mfpu=neon -mfloat-abi=hard`, and all 20 voices x 4 texts ran under
  `qemu-arm-static` 7.2.0 (installed from the multiarch 7.2.0-1 release). 76/80 cases
  match baseline; all four OneCore Eva texts differ. The same Eva digest is produced by
  the baseline d56a82e ARMv7 build and by a VFPv3 scalar-only ARMv7 build, so the mismatch
  is pre-existing 32-bit ARM numeric behavior, not this tree's changes.
* **Not measured:** native phone speed of the NEON paths, audio callback/binder timing on
  Android, bionic-vs-glibc math edge cases, and an actual arm64-v8a or armeabi-v7a APK
  build. QEMU proves bit equality only.

## Cleanup and bug-audit status

The cleanup and full bug hunt are recorded in `docs/BUGS.md`. All fixed corrupt-input and lifecycle defects keep the same PCM; the final host and AArch64 qemu 80-case comparisons match baseline (`20 voices x 4 texts`), and the tables above are the final rerun. The remaining open items are listed in `docs/BUGS.md`.

## What changed and why it is safe

1. **OneCore synthetic voices stream per synthesis block.** `engine/zb_synth_int.c` vocodes
   one LSF chunk at a time and pushes each wave block to the sink immediately. First audio
   drops from ~3.6–4.1 ms to ~0.9–1.0 ms. Per-block state and silence zeroing match the
   whole-buffer pass, so PCM is identical.
2. **OneCore neural voices stream vocoding/wave blocks.** `engine/zb_vocoder.c` generalizes
   `ZbVocRun` to explicit LSF order and multi-band excitation; `engine/eva_voice.c` feeds the
   first phone block to the wave stage as soon as the network has produced the utterance
   frames. The network still runs over the whole utterance first because LSTM/MLPG
   dependencies require it.
3. **Exact AVX2/NEON math for neural voices.** `engine/eva_nn.c` computes `tanh` and sigmoid
   (`expf` + reciprocal) with an exact reproduction of glibc's table/double polynomial
   algorithms on the fast path, with a scalar libm fallback for edge lanes. On x86 this is
   8-wide AVX2; on AArch64 it is the equivalent NEON port. LSTM gate arithmetic is fused
   into independent vector loops and the extra `memcpy` is removed. Eva drops from
   ~22.2 ms to ~10.4 ms ttfp (~3.8x vs baseline); Sarah/Matilda also drop sharply because
   their dense layers use sigmoid.
4. **Bit-exact SIMD integer dot products and batched feed-forward rows.**
   `engine/eva_nn.c` uses SSE2/AVX2 on x86 and exact NEON on AArch64 for integer
   quantisation and dot products; feed-forward (Sarah/Matilda) batches 16 rows over
   AVX2/NEON groups so each weight row is reused from L1 cache before reloading. A
   persistent per-engine pool (`EvaPool`, created once in `eva_net_load`) splits rows when
   at least two CPUs are online and reuses scratch buffers; no worker thread is created per
   utterance. Integer addition is associative and int16 products wrap identically, so
   results are bit-exact.
5. **Vocoder cleanup and exact vector work.** `engine/zb_vocoder_int.c` computes the
   synthetic all-pole filter's int64 tap sum with AVX2 (exact, no overflow; reordering is
   safe for integer sums). `engine/zb_vocoder.c` vectorizes the exact double LSP-to-LPC
   recurrence, uses a stack filter buffer, and stores pulse marks as bytes. Multi-band
   excitation keeps the per-sample accumulation order.
6. **SAPI 4 fast data access.** The portable DLL image lookup (`DLLVAR`/`DLLPTR`) is inlined
   with a bounds fast path and weak fallback for host unit tests; the x87 `fistp` rounding
   helper uses SSE2 `cvtsd2si` on x86 (same round-to-nearest-even and indefinite value),
   with the portable `nearbyint` fallback elsewhere. SAPI 4 ttfp drops ~12–13%.
7. **SAPI 5 decoded-unit cache.** Cached decoded LPC units reuse the continuous voice state
   exactly; SAPI 5 warm ttfp drops ~30–40% with unchanged cold time. SAPI 5 LPC ring buffer
   was not kept (see rejected).
8. **Anna decoder and renderer.** `anna_dec_wmav.c` caches decoded blocks keyed by exact
   read start sample (including the pre-roll/retry path), uses runtime AVX2 (x86) or NEON
   (AArch64) exact glibc `logf`/`powf`/`expf`/`cosf` equivalents, `fir16` ILP and unrolled
   `fft64`; `anna_decoder_open` reads the IDX block in one `fread` instead of per-block
   2-byte reads. `anna_render.c` evaluates four WSOLA splice candidates at once and fills
   with `memcpy`. Warm ttfp drops from 1.86 to 0.53 ms; cold total from 15.2 to 12.1 ms;
   open drops ~6.48 to ~5.65 ms.
9. **Benchmark harness.** `bench/tts_bench.c` aligns NULL event callbacks;
   `bench/build_engines.sh` links OneCore with `-lm -pthread`.
10. **Tests:** existing native host tests (including `zb_voc_stream_host_test` and
   `eva_dot_host_test`), JNI PCM tests, SAPI 4 JNI tests and 12 JVM JUnit tests all pass.
11. **ARM NEON and open-path changes:** exact NEON ports for Eva quantisation/dot
   products/tanh/sigmoid/gates, vocoder LSP-to-LPC and int64 all-pole, Anna bin math and
   filters; runtime dispatch keeps scalar fallback; Android CMake gained per-ABI ARM
   flags; Anna bulk IDX read and OneCore arc parser/CSR setup were tightened. Details and
   the 80-case qemu digest proof are in the ARM section above.

## Tried and rejected

* **Fast-math or FP-contraction flags** (`-ffast-math`, etc.): would change floating-point
  rounding and therefore PCM. Not used; the build keeps `-ffp-contract=off -fno-fast-math`.
* **Moving `callback.start()` before the first audio pull** (to overlap AudioTrack setup
  with synthesis): if the engine fails before its first PCM block, the system fallback
  engine needs to call `start()` with its own sample rate. Pre-starting would either break
  fallback or send fallback audio at the wrong rate. It also cannot be measured without a
  real `AudioTrack`.
* **Parallelising `lin_fwd` across threads for Eva's recurrent layers / re-laying weights**:
  the recurrent layers are sequential at the bottom and memory-bandwidth bound; thread
  overhead per layer would hurt sub-millisecond first blocks. Eva's rows are already
  row-major and streamed linearly; a re-layout would add gathers without a cache win. The
  feed-forward batch path uses the persistent per-engine pool instead.
* **SAPI 5 LPC ring buffer rewrite**: tested A/B, consistently ~2–3% slower than the
  original filter; reverted.
* **Eva feed-forward batch 32**: slower than batch 16 on this VM because the 32-row
  quantized input exceeds L1; kept batch 16.
* **Parallelising or reassociating all-pole filters with floating-point taps**: forbidden
  because it changes rounding/PCM. Only exact integer sums and exact per-lane double/float
  operations were vectorized.
* **Replacing the int16 dot product with scalar**: measured 21.6 ms for Sarah vs 18.4 ms
  with SIMD; rejected.
* **Kotlin pipeline changes**: the measured JVM overhead is ~0.12 ms; there was no
  measurable cost left to remove safely.

## What is left to try

* **ARM/NEON on-device measurement and APK build**: the NEON ports are cross-compiled and
  qemu-verified bit-exact on AArch64; ARMv7 ran under qemu and matched 76/80 (the four
  OneCore Eva texts differ at baseline too). Native phone speed, arm64-v8a/armeabi-v7a APK
  packaging and Android bionic math edge cases still need a CI/NDK build and a real device.
* **Eva recurrent weight stream**: Eva's per-step V matvec reads ~0.65 MB of int8 weights
  per LSTM step (~83 MB per utterance) and is L2/L3-bandwidth bound; rows are already
  contiguous, and the recurrent layers remain single-threaded. An exact multi-thread or
  compression scheme for that V stream is still open.
* **More exact neural/vocoder vector work**: exact vector double `cos` in the vocoder,
  MLPG smoothing, and synthetic `zb_synth_int`/`eva_voice.c` self-time remain; those files
  have no new SIMD path and keep their serial rounding order. Each is smaller than the work
  already done and needs bit-exact libm/algorithm reproduction. Anna `synth16` and SAPI
  all-pole filters are likewise still scalar.
* **SAPI 4 `dsp_allpole` and SAPI 5 `sam_synth_segment`**: dominated by serialised
  float/double recursion rounding; a safe rewrite needs a bit-exact parallel formulation.
* **Real device work**: measure real `AudioTrack`/binder latency, first-chunk scheduling and
  ARM NEON timings on a phone; and check Anna cache behavior on the Android JNI path
  with varied texts.

## Rerun commands

From the repository root (voice data folders are yours, not committed):

```sh
export TTS_BENCH_SAPI4_DIR=/path/to/sapi4
export TTS_BENCH_SAPI5_DIR=/path/to/sapi5
export TTS_BENCH_ANNA_DIR=/path/to/anna
export TTS_BENCH_ONECORE_DIR=/path/to/voice

# Build the four real-engine harness binaries.
BENCH_OUT=/tmp/sapidroid-bench sh bench/build_engines.sh

# Run every voice (JSON lines; ROUNDS and TEXT are optional).
BIN_DIR=/tmp/sapidroid-bench ROUNDS=15 TEXT="Hello, this is a latency test." \
  sh bench/run_engines.sh

# JVM pipeline harness (needs JDK 17 and kotlinc; KOTLIN_HOME contains bin/kotlinc).
JAVA_HOME=/path/to/jdk17 KOTLIN_HOME=/path/to/kotlinc \
  sh bench/jvm/run_jvm_bench.sh
```

To reproduce the baseline, extract the tree at the commit before these optimisation commits
and copy `bench/` into it, then run the same `build_engines.sh` with a different `BENCH_OUT`.


## Final rerun — 2026-12-23 (mmap open path and exact SIMD)

Fresh process benchmark: 3 interleaved baseline/final repetitions of `ROUNDS=15`, fixed text
"Hello, this is a latency test."; median of the three repetition medians. `open` is the
first voice open in the process; `cold` is the first utterance immediately after open.
Baseline is `/tmp/sapidroid-bench-base` (same harness/flags). All 20 voices had identical
sample counts and per-call/all-sequence PCM digests (`samples`, `digest`, `all_digest`).

| Engine | Voice | Baseline ttfp (ms) | Final ttfp (ms) | Speed-up | Baseline total (ms) | Final total (ms) | Baseline open (ms) | Final open (ms) | Baseline cold ttfp (ms) | Final cold ttfp (ms) | Baseline cold total (ms) | Final cold total (ms) | PCM same |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|:---:|
| SAPI 4 | Sam | 1.083 | 0.958 | 1.13x | 3.777 | 3.573 | 3.492 | 3.643 | 1.156 | 1.089 | 4.031 | 3.720 | yes |
| SAPI 4 | Mike | 1.060 | 0.960 | 1.10x | 4.093 | 3.890 | 3.757 | 3.935 | 1.148 | 1.035 | 4.282 | 4.140 | yes |
| SAPI 4 | Mary | 1.087 | 0.937 | 1.16x | 4.038 | 3.812 | 3.777 | 4.073 | 1.171 | 1.136 | 4.339 | 4.040 | yes |
| SAPI 5 | Sam | 0.308 | 0.221 | 1.39x | 2.653 | 1.940 | 1.223 | 1.269 | 0.386 | 0.431 | 2.715 | 3.016 | yes |
| SAPI 5 | Mike | 0.775 | 0.494 | 1.57x | 2.840 | 1.828 | 1.406 | 1.387 | 0.942 | 1.000 | 3.246 | 3.360 | yes |
| SAPI 5 | Mary | 0.740 | 0.450 | 1.64x | 2.599 | 1.658 | 1.431 | 1.410 | 0.901 | 1.003 | 2.888 | 3.061 | yes |
| Anna | Anna | 1.954 | 0.547 | 3.57x | 14.991 | 2.077 | 6.647 | 7.091 | 2.310 | 2.037 | 15.453 | 12.319 | yes |
| OneCore | David | 0.820 | 0.826 | 0.99x | 2.930 | 2.830 | 13.210 | 7.260 | 1.211 | 1.493 | 3.413 | 3.570 | yes |
| OneCore | Zira | 3.628 | 1.009 | 3.60x | 3.743 | 3.476 | 11.077 | 5.887 | 4.091 | 1.440 | 4.215 | 4.014 | yes |
| OneCore | Mark | 3.635 | 0.976 | 3.72x | 3.753 | 3.478 | 10.820 | 5.911 | 4.112 | 1.399 | 4.222 | 4.009 | yes |
| OneCore | Eva | 40.765 | 11.600 | 3.51x | 40.862 | 14.863 | 10.663 | 6.344 | 41.510 | 12.383 | 41.608 | 15.622 | yes |
| OneCore | Sarah | 19.005 | 7.440 | 2.55x | 19.128 | 10.974 | 10.773 | 6.183 | 19.721 | 7.926 | 19.850 | 11.527 | yes |
| OneCore | Matilda | 16.527 | 6.568 | 2.52x | 16.644 | 8.876 | 10.272 | 6.092 | 17.133 | 7.048 | 17.250 | 9.357 | yes |
| OneCore | George | 3.845 | 0.967 | 3.98x | 3.962 | 3.648 | 10.672 | 5.862 | 4.304 | 1.409 | 4.420 | 4.192 | yes |
| OneCore | Susan | 4.096 | 1.038 | 3.95x | 4.237 | 3.870 | 10.854 | 5.837 | 4.584 | 1.449 | 4.715 | 4.414 | yes |
| OneCore | Hazel | 0.907 | 0.922 | 0.98x | 3.125 | 3.014 | 11.895 | 5.823 | 1.264 | 1.367 | 3.580 | 3.569 | yes |
| OneCore | James | 0.822 | 0.838 | 0.98x | 2.929 | 2.824 | 11.584 | 5.789 | 1.182 | 1.288 | 3.411 | 3.357 | yes |
| OneCore | Linda | 0.821 | 0.876 | 0.94x | 2.828 | 2.781 | 12.443 | 5.816 | 1.173 | 1.324 | 3.250 | 3.290 | yes |
| OneCore | Richard | 0.803 | 0.835 | 0.96x | 2.789 | 2.713 | 11.868 | 5.882 | 1.137 | 1.289 | 3.190 | 3.247 | yes |
| OneCore | Catherine | 0.853 | 0.888 | 0.96x | 2.944 | 2.878 | 11.862 | 5.823 | 1.223 | 1.367 | 3.401 | 3.440 | yes |

### What this rerun measured and rejected

* **OneCore FST scatter pool (measured, rejected, reverted):** a compile-time option
  (`ZF1_FSTPM_SCATTER_THREADS`) split the CSR scatter pass across two persistent pthreads
  using per-thread counts, a prefix pass and a stable chunked scatter. On this 2-vCPU VM
  the isolated parse loop was slower with two threads: scalar avg 4.03/4.03/4.13 ms vs
  two-thread avg 4.66/4.81/4.45 ms (100 opens; phases: counts ~0.32 ms, prefix ~0.15 ms,
  parallel scatter ~0.79 ms vs scalar scatter ~1.10 ms). PCM digest for David stayed
  identical (`3e7398a9456c3545`), but the extra passes and thread creation dominate at two
  cores. The option and code were reverted; no build flag or behavior change remains.
* **Hardening in this tree:** OneCore FST/poly parser growth OOM and corrupt bstate, arc,
  DLIST, label, CRF trie/weight indices now fail cleanly; SAPI 4 early-OOM helpers and
  unitsel sites are guarded; Sapple IPA cache checks size + SHA-256; Anna `anna_norm.c`
  full line review fixed null constructor inputs and XML lookahead cursor restore.
  Failing-before/passing-after cases and test names are listed in `docs/BUGS.md`.
* **Load/open path:** mapping APM/DAT read-only cut OneCore fresh-process open from about
  10.3–13.2 ms to 5.8–7.3 ms in this rerun (David 13.21 -> 7.26 ms; Zira 11.08 -> 5.89 ms;
  Mark 10.82 -> 5.91 ms). An earlier quieter run on this shared VM measured 5.3–5.9 ms
  (David 13.03 -> 5.54; Zira 10.71 -> 5.42; Mark 10.58 -> 5.32), so the open win is real
  but VM load shifts absolute medians. A warm 1,500-open loop showed a smaller gain
  (~5.8 -> ~5.2 ms) because the pages were already cached; the fresh-process cold open is
  the user-visible win. Cold first-utterance time is roughly flat (slight page-fault cost
  on first touch) while cold total time is similar or lower (Anna 15.45 -> 12.32 ms;
  Matilda 17.25 -> 9.36 ms, noisy two-thread scheduling). An in-memory read fallback still
  exists for non-POSIX targets.
* **David / OneCore synthesis:** David's synth loop is HMM/MLPG bounded; its measured ttfp
  is 0.82 ms (baseline 0.82 ms), so no change was kept there. The exact SSE2/NEON noise
  kernels in `zb_vocoder_int.c`/`zb_vocoder.c` were verified by random-vector tests and by
  identical digests for all 16 OneCore voices, including David; timing effect is within
  noise (~0.03 ms on the load test, no ttfp change beyond ±5%).
* **Anna:** exact SSE2/NEON `synth16`/`fir16` kernels match scalar bit-for-bit on x86 and
  qemu AArch64; real Anna timing is unchanged within noise because the compiler already
  vectorised the safe parts. No new SIMD was added to Anna lags 1..3 (serial).
* **Rejected OneCore FST parser ideas:** linked adjacency (about 0.3–0.5 ms open saved but
  ~1 MB extra memory and slower FST match/cold ttfp), two-pass arc parser (previous turn;
  slower), branchless arc decode (slower); all PCM-identical but reverted.
* **Rejected Eva recurrent changes:** weights are already contiguous row-major and read
  linearly; recurrent LSTM steps have a serial hidden-state dependency and ~0.65 MB V
  matrix per step. A persistent worker pool exists only for the feed-forward rows (Sarah,
  Matilda); a recurrent pool/layout experiment was not kept without a measured win.
* **Rejected Android per-utterance work:** engine/wave handles are already cached/open
  across sentences; `setRate`/`setPitch`/SAPI4 `toByteArray`/PCM chunk allocations are one
  small JNI call per block and were not measurable in the JVM benchmark (~0.12 ms total
  pipeline overhead); no behavior-changing rewrite was kept.

### ARM / qemu final verification

Rebuilt static AArch64 musl binaries from current HEAD (`-O3 -ffp-contract=off
-fno-fast-math -fno-finite-math-only`) and ran all 20 voices x 4 texts under
`qemu-aarch64-static` 7.2.0: **80 cases, 0 mismatches**, same sample counts and digests as
baseline (SAPI 4 compared with x86 musl for the known glibc/musl `libm` rounding case;
SAPI 5, Anna and OneCore compared directly with glibc baseline/current). Rebuilt
`anna_wmav_kernel_test` and `zb_noise_simd_host_test` for AArch64 and ran them under qemu:
both passed (host x86 also passed).

Rebuilt static ARMv7 musl binaries (`arm-linux-musleabihf-gcc` 11.2.1, `-march=armv7-a
-mfpu=neon -mfloat-abi=hard`) and ran the same 80 cases under `qemu-arm-static` 7.2.0:
**76/80 match**, with 4 mismatches all in OneCore Eva (text 0: baseline `a7661151a3c4fe46`
vs ARMv7 `62fa770d67ce56e3`, same 37,826 samples; text 1: `72010d714bf21430` vs
`5b4fa93cce534699`, same 79,813; text 2: `a167fae760368aae` vs `7b1dbf4a8ece5975`,
30,849 vs 30,859 samples; text 3: `1a800b3812d6e3d9` vs `b0152b50685220e8`, same 94,641).
The baseline d56a82e ARMv7 build reproduces the same Eva digest (`62fa770d67ce56e3`) and a
VFPv3 scalar-only ARMv7 build also produces it, so the difference predates this turn and
is not caused by NEON flags or the hardening changes. All other 76 cases (SAPI 4, SAPI 5,
Anna and the other 15 OneCore voices) match baseline. Fixing the Eva ARMv7 numeric
difference remains open.
