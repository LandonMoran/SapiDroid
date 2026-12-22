# SapiDroid latency benchmarks

Measured 2026-12-22 on the Linux cloud sandbox (x86_64, shared 2-vCPU, AVX2/SSE4.1 present,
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
  the glibc baseline/current directly. Both `armv5` scalar and `armv7-a+neon` ARM builds of
  the OneCore engine also compile cleanly with `arm-linux-musleabihf-gcc`.
* `tts_bench` records an FNV-1a digest of every utterance's PCM and `all_digest` over the
  whole call sequence. SAPI 4 and SAPI 5 use a continuing RNG, so their per-call digest
  changes between calls by design (`stable=false`); baseline and final match per call and
  over the sequence.

## Baseline vs final — native engines

| Engine | Voice | Baseline ttfp (ms) | Final ttfp (ms) | Speed-up | Baseline total (ms) | Final total (ms) | Baseline cold ttfp (ms) | Final cold ttfp (ms) | Baseline cold total (ms) | Final cold total (ms) | PCM identical |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|:---:|
| SAPI 4 | Sam | 1.073 | 0.945 | **1.14x** | 3.770 | 3.522 | 1.158 | 1.025 | 3.873 | 3.714 | yes |
| SAPI 4 | Mike | 1.073 | 0.941 | **1.14x** | 4.080 | 3.830 | 1.145 | 1.042 | 4.197 | 4.037 | yes |
| SAPI 4 | Mary | 1.057 | 0.936 | **1.13x** | 3.992 | 3.755 | 1.120 | 1.035 | 4.186 | 3.897 | yes |
| SAPI 5 | Sam | 0.292 | 0.217 | **1.35x** | 2.538 | 1.939 | 0.375 | 0.390 | 2.710 | 2.775 | yes |
| SAPI 5 | Mike | 0.761 | 0.493 | **1.54x** | 2.804 | 1.808 | 0.880 | 0.936 | 2.970 | 3.150 | yes |
| SAPI 5 | Mary | 0.732 | 0.448 | **1.63x** | 2.580 | 1.647 | 0.860 | 0.934 | 2.762 | 2.945 | yes |
| Anna | Anna | 1.863 | 0.528 | **3.53x** | 14.828 | 2.064 | 2.250 | 1.976 | 15.763 | 12.106 | yes |
| OneCore | David | 0.818 | 0.807 | **1.01x** | 2.918 | 2.789 | 1.177 | 1.166 | 3.362 | 3.240 | yes |
| OneCore (synthetic) | Zira | 3.615 | 0.936 | **3.86x** | 3.734 | 3.411 | 4.030 | 1.285 | 4.144 | 3.832 | yes |
| OneCore (synthetic) | Mark | 3.608 | 0.918 | **3.93x** | 3.718 | 3.404 | 4.024 | 1.246 | 4.136 | 3.782 | yes |
| OneCore (neural) | Eva | 40.972 | 10.398 | **3.94x** | 41.066 | 13.602 | 40.576 | 10.902 | 40.670 | 14.109 | yes |
| OneCore (neural) | Sarah | 19.414 | 8.022 | **2.42x** | 19.534 | 11.409 | 20.546 | 8.732 | 20.667 | 12.130 | yes |
| OneCore (neural) | Matilda | 16.867 | 6.283 | **2.68x** | 16.983 | 8.478 | 17.322 | 7.931 | 17.439 | 10.156 | yes |
| OneCore (synthetic) | George | 3.893 | 0.929 | **4.19x** | 4.010 | 3.599 | 4.467 | 1.296 | 4.583 | 4.013 | yes |
| OneCore (synthetic) | Susan | 4.167 | 0.994 | **4.19x** | 4.299 | 3.821 | 4.592 | 1.329 | 4.733 | 4.229 | yes |
| OneCore | Hazel | 0.899 | 0.886 | **1.01x** | 3.194 | 2.980 | 1.237 | 1.271 | 3.521 | 3.498 | yes |
| OneCore | James | 0.827 | 0.811 | **1.02x** | 2.993 | 2.789 | 1.148 | 1.148 | 3.315 | 3.180 | yes |
| OneCore | Linda | 0.834 | 0.814 | **1.02x** | 2.867 | 2.727 | 1.170 | 1.150 | 3.236 | 3.102 | yes |
| OneCore | Richard | 0.794 | 0.784 | **1.01x** | 2.764 | 2.642 | 1.129 | 1.115 | 3.159 | 3.034 | yes |
| OneCore | Catherine | 0.845 | 0.834 | **1.01x** | 2.932 | 2.801 | 1.214 | 1.205 | 3.384 | 3.243 | yes |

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
  sum, no overflow; source state order unchanged).
* **`app/src/main/cpp/anna/anna_dec_wmav.c`:** NEON `logf`/`cosf`/`powf`/`expf` bin
  helpers, LSP-to-LPC and spectral post-filter with scalar fallback for mismatch/edge lanes.
  `anna_decoder_open` now reads the whole IDX block with one allocation/fread instead of a
  2-byte `fread` loop (Anna open median ~6.48 -> ~5.65 ms).
* **No new SIMD path existed in `zb_synth_int.c` or `eva_voice.c`:** their synthesis
  all-pole/streaming loops are serial with rounding-order dependence and remain scalar.
  Anna `synth16`, SAPI 4 `dsp_allpole` and SAPI 5 `sam_synth_segment` are likewise scalar;
  no new vector path was added there.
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
| SAPI 4 | Sam | 3.28 | 3.31 | 1.16 | 1.02 | 3.87 | 3.71 |
| SAPI 4 | Mike | 3.66 | 3.83 | 1.15 | 1.04 | 4.20 | 4.04 |
| SAPI 4 | Mary | 3.69 | 3.76 | 1.12 | 1.03 | 4.19 | 3.90 |
| SAPI 5 | Sam | 1.18 | 1.23 | 0.38 | 0.39 | 2.71 | 2.77 |
| SAPI 5 | Mike | 1.23 | 1.34 | 0.88 | 0.94 | 2.97 | 3.15 |
| SAPI 5 | Mary | 1.29 | 1.51 | 0.86 | 0.93 | 2.76 | 2.94 |
| Anna | Anna | 6.48 | 5.65 | 2.25 | 1.98 | 15.76 | 12.11 |
| OneCore | David | 13.29 | 12.87 | 1.18 | 1.17 | 3.36 | 3.24 |
| OneCore | Zira | 10.98 | 11.47 | 4.03 | 1.28 | 4.14 | 3.83 |
| OneCore | Mark | 10.90 | 10.41 | 4.02 | 1.25 | 4.14 | 3.78 |
| OneCore | Eva | 10.86 | 10.18 | 40.58 | 10.90 | 40.67 | 14.11 |
| OneCore | Sarah | 10.77 | 9.81 | 20.55 | 8.73 | 20.67 | 12.13 |
| OneCore | Matilda | 10.65 | 9.91 | 17.32 | 7.93 | 17.44 | 10.16 |
| OneCore | George | 10.88 | 10.25 | 4.47 | 1.30 | 4.58 | 4.01 |
| OneCore | Susan | 11.02 | 10.34 | 4.59 | 1.33 | 4.73 | 4.23 |
| OneCore | Hazel | 12.01 | 11.64 | 1.24 | 1.27 | 3.52 | 3.50 |
| OneCore | James | 11.59 | 11.19 | 1.15 | 1.15 | 3.31 | 3.18 |
| OneCore | Linda | 12.50 | 12.16 | 1.17 | 1.15 | 3.24 | 3.10 |
| OneCore | Richard | 11.85 | 11.46 | 1.13 | 1.11 | 3.16 | 3.03 |
| OneCore | Catherine | 12.08 | 11.45 | 1.21 | 1.21 | 3.38 | 3.24 |

### Cross-build and ARM verification limits

* AArch64 cross build: `aarch64-linux-musl-gcc` 11.2.1, static `-O3 -ffp-contract=off
  -fno-fast-math -fno-finite-math-only`, all four engine harness binaries built and run
  under `qemu-aarch64-static` 7.2.0.
* ARMv7 checks: `arm-linux-musleabihf-gcc` built the OneCore engine with its default
  ARMv5/scalar target and with `-march=armv7-a+neon`; both compile. There is no
  `qemu-arm` here, so ARMv7 binaries were not run.
* **Not measured:** native phone speed of the NEON paths, audio callback/binder timing on
  Android, bionic-vs-glibc math edge cases, and an actual arm64-v8a APK build. QEMU proves
  bit equality only.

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
  qemu-verified bit-exact, but native phone speed, arm64-v8a APK packaging and Android
  bionic math edge cases still need a CI/NDK build and a real device. ARMv7 was
  compile-checked only.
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
