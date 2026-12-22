# SapiDroid latency benchmarks

Measured 2026-12-22 on the Linux cloud sandbox (x86_64, shared 2-vCPU, AVX2/SSE4.1 present,
`cc` = GCC 13). The goal is the shortest time to first speech without changing any
synthesized sample.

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
  real `AudioTrack` start cost, ARM/NEON speed of the new x86 AVX2 paths, and the APK build
  (no Android SDK/NDK in this sandbox).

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
* `tts_bench` records an FNV-1a digest of every utterance's PCM and `all_digest` over the
  whole call sequence. SAPI 4 and SAPI 5 use a continuing RNG, so their per-call digest
  changes between calls by design (`stable=false`); baseline and final match per call and
  over the sequence.

## Baseline vs final — native engines

| Engine | Voice | Baseline ttfp (ms) | Final ttfp (ms) | Speed-up | Baseline total (ms) | Final total (ms) | Baseline cold ttfp (ms) | Final cold ttfp (ms) | Baseline cold total (ms) | Final cold total (ms) | PCM identical |
|---|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|:---:|
| SAPI 4 | Sam | 1.076 | 0.943 | 1.14x | 3.768 | 3.500 | 1.162 | 1.028 | 3.914 | 3.655 | yes |
| SAPI 4 | Mike | 1.044 | 0.937 | 1.11x | 4.058 | 3.817 | 1.119 | 1.015 | 4.230 | 4.002 | yes |
| SAPI 4 | Mary | 1.065 | 0.941 | 1.13x | 4.009 | 3.760 | 1.128 | 1.019 | 4.152 | 3.898 | yes |
| SAPI 5 | Sam | 0.292 | 0.214 | **1.36x** | 2.545 | 1.934 | 0.402 | 0.396 | 2.714 | 2.778 | yes |
| SAPI 5 | Mike | 0.760 | 0.485 | **1.57x** | 2.808 | 1.802 | 0.885 | 0.909 | 2.966 | 3.090 | yes |
| SAPI 5 | Mary | 0.732 | 0.445 | **1.64x** | 2.579 | 1.638 | 0.867 | 0.889 | 2.758 | 2.805 | yes |
| Anna | Anna | 1.862 | 0.528 | **3.53x** | 14.845 | 2.051 | 2.214 | 1.867 | 15.277 | 12.013 | yes |
| OneCore | David | 0.817 | 0.811 | 1.01x | 2.913 | 2.803 | 1.173 | 1.165 | 3.337 | 3.223 | yes |
| OneCore (synthetic) | Zira | 3.596 | 0.934 | **3.85x** | 3.710 | 3.405 | 4.049 | 1.268 | 4.164 | 3.804 | yes |
| OneCore (synthetic) | Mark | 3.608 | 0.923 | **3.91x** | 3.719 | 3.420 | 4.019 | 1.242 | 4.129 | 3.851 | yes |
| OneCore (neural) | Eva | 39.951 | 10.498 | **3.81x** | 40.045 | 13.725 | 40.451 | 11.001 | 40.552 | 14.228 | yes |
| OneCore (neural) | Sarah | 18.484 | 8.040 | **2.30x** | 18.604 | 11.451 | 18.924 | 8.769 | 19.045 | 13.245 | yes |
| OneCore (neural) | Matilda | 16.011 | 7.229 | **2.21x** | 16.127 | 9.445 | 16.597 | 7.832 | 16.733 | 10.034 | yes |
| OneCore (synthetic) | George | 3.805 | 0.934 | **4.07x** | 3.926 | 3.613 | 4.217 | 1.278 | 4.334 | 4.014 | yes |
| OneCore (synthetic) | Susan | 4.055 | 0.997 | **4.07x** | 4.190 | 3.830 | 4.466 | 1.326 | 4.597 | 4.226 | yes |
| OneCore | Hazel | 0.889 | 0.880 | 1.01x | 3.098 | 2.978 | 1.236 | 1.215 | 3.516 | 3.392 | yes |
| OneCore | James | 0.817 | 0.810 | 1.01x | 2.917 | 2.806 | 1.139 | 1.133 | 3.318 | 3.181 | yes |
| OneCore | Linda | 0.813 | 0.810 | 1.00x | 2.817 | 2.715 | 1.152 | 1.149 | 3.216 | 3.115 | yes |
| OneCore | Richard | 0.789 | 0.785 | 1.01x | 2.757 | 2.657 | 1.116 | 1.112 | 3.156 | 3.038 | yes |
| OneCore | Catherine | 0.848 | 0.835 | 1.02x | 2.944 | 2.816 | 1.179 | 1.173 | 3.351 | 3.230 | yes |

David/Hazel/James/Linda/Richard/Catherine paths are HMM/synthetic engines that were mostly
unchanged (AVX2 LSP-to-LPC and byte-sized mark buffers gave a small total-time gain). Zira,
Mark, George and Susan use the same integer vocoder; their total time includes the new
AVX2 integer all-pole filter, and their first audio comes from streaming the first block.

### Fidelity proof (native)

For all 20 voices, baseline and final produced the same sample count, the same per-utterance
PCM digest and the same `all_digest` over the benchmark sequence. In addition, we compared
**20 voices × 4 different texts = 80 runs** (short sentence, pangram, digits/time, and a
long repeated text that exceeds Anna's 32,768-sample cache cap): all 80 had identical sample
counts, per-utterance digests and sequence digests.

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
3. **Exact AVX2 math for neural voices.** `engine/eva_nn.c` now computes `tanh` and sigmoid
   (`expf` + reciprocal) 8-wide with an exact reproduction of glibc 2.39's table/double
   polynomial algorithms on the fast path, with a scalar libm fallback for edge lanes. LSTM
   gate arithmetic is fused into independent vector loops and the extra `memcpy` is removed.
   Eva drops from ~22.2 ms to ~10.5 ms ttfp (3.81x vs baseline); Sarah/Matilda also drop
   sharply because their dense layers use sigmoid.
4. **Bit-exact SIMD integer dot products and batched feed-forward rows.**
   `engine/eva_nn.c` uses SSE2/NEON/runtime AVX2 integer dot products, and feed-forward
   (Sarah/Matilda) batches 16 rows over 8-lane AVX2 groups so each weight row is reused from
   L1 cache before reloading; worker threads split rows when at least two CPUs are online.
   Integer addition is associative and int16 products wrap identically, so results are
   bit-exact.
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
   read start sample (including the pre-roll/retry path), uses runtime AVX2 exact glibc
   `logf`/`powf`/`expf`/`cosf` equivalents, `fir16` ILP and unrolled `fft64`;
   `anna_render.c` evaluates four WSOLA splice candidates at once and fills with `memcpy`.
   Warm ttfp drops from 1.86 to 0.53 ms; cold total from 15.2 to 12.0 ms.
9. **Benchmark harness.** `bench/tts_bench.c` aligns NULL event callbacks;
   `bench/build_engines.sh` links OneCore with `-lm -pthread`.
10. **Tests:** existing native host tests (including `zb_voc_stream_host_test` and
   `eva_dot_host_test`), JNI PCM tests, SAPI 4 JNI tests and 12 JVM JUnit tests all pass.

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
  overhead per layer would hurt sub-millisecond first blocks. The feed-forward batch path
  does use threads at utterance granularity.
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

* **ARM/NEON**: the new tanh/expf sigmoid, LSP-to-LPC and integer all-pole AVX2 paths fall
  back to scalar on ARM. Porting the exact algorithms to NEON could bring the same gains to
  phones; the portable scalar fallback is already correct and tested by digests.
* **Neural V/U/P weight stream**: Eva's per-step V matvec reads ~0.65 MB of int8 weights
  per LSTM step (~83 MB per utterance) and is L2/L3-bandwidth bound. A persistent thread
  pool with spin barriers or a weight layout/compression study could help on multi-core
  devices, but per-call thread creation was rejected and output must stay exact.
* **More exact neural/vocoder vector work**: exact vector double `cos` in the vocoder,
  MLPG smoothing, and synthetic `zb_synth_int` self-time remain; each is smaller than the
  work already done and needs bit-exact libm/algorithm reproduction.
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
