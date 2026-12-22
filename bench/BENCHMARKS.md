# SapiDroid latency benchmarks

Measured 2026-12-22 on the Linux cloud sandbox (x86_64, shared CPU, AVX2/SSE4.1 present,
`cc` = GCC). The task was to make time to first speech as short as possible without
changing any synthesized sample.

## What was measured, and where

* **Native engines** (`SAPI 4`, `SAPI 5`, `Anna`, `OneCore` HMM and neural voices): the
  real engine C sources from this repository, compiled into `bench/tts_bench.c` and driven
  with real voice data. This measures the same engine code the APK runs, including all
  synthesis, vocoding and waveform stages, up to the first PCM callback and through the
  last PCM callback. It does not include Android binder IPC or `AudioTrack` setup.
* **Android TTS pipeline** (`SapiDroidService`, `SapiDroidWorkerService`, `StreamingText`,
  `SpeechRates`, `PcmSink`): the real Kotlin sources, compiled and run on a desktop JVM
  with the Android boundary faked (`bench/jvm/stubs`: `Service`, `TextToSpeechService`,
  `SynthesisCallback`, `IBinder`, `Log`, fake native engines that deliver 49,120 samples in
  2,048-sample blocks immediately). This measures service -> worker hand-off, worker audio
  queue, pull chunking, callbacks and text chunking with **zero engine cost**. It does not
  measure real cross-process binder copies or real `AudioTrack` creation; those need a
  device.
* **Not measured here:** real Android device/emulator latency, real binder round trips,
  real `AudioTrack` start cost, and the APK build (no Android SDK/NDK in this sandbox).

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
* `tts_bench` opens the voice once (handle open time is reported as `open_ms`; on Android
  the service pre-opens the selected voice in its warm-up thread), does 3 warm-up
  utterances, then `ROUNDS=20` measured utterances. It reports median and p95 of:
  * `ttfp`: call -> first PCM callback (time to first speech),
  * `total`: call -> last PCM callback.
* Baseline was built from `git archive HEAD` (the unmodified tree) with the **same**
  harness and compiler flags. Raw JSON per voice is written by `run_engines.sh`.
* To reduce shared-VM clock/load noise, the table below is the median of **3 interleaved
  baseline/final repetitions** (each repetition itself a 20-round median). Sub-millisecond
  values still move about ±5%; the large changes are far above that.
* `tts_bench` also records an FNV-1a digest of every utterance's PCM and `all_digest`
  over the whole call sequence.

## Baseline vs final — native engines

| Engine | Voice | Baseline ttfp median (ms) | Final ttfp median (ms) | Speed-up | Baseline ttfp p95 (ms) | Final ttfp p95 (ms) | Baseline total median (ms) | Final total median (ms) | PCM identical |
|---|---|---:|---:|---:|---:|---:|---:|---:|:---:|
| SAPI 4 | Sam | 1.077 | 1.047 | 1.03x | 1.087 | 1.061 | 3.761 | 3.733 | yes |
| SAPI 4 | Mike | 1.071 | 1.056 | 1.01x | 1.092 | 1.101 | 4.080 | 4.071 | yes |
| SAPI 4 | Mary | 1.044 | 1.049 | 1.00x | 1.050 | 1.089 | 4.050 | 4.025 | yes |
| SAPI 5 | Sam | 0.294 | 0.297 | 1.00x | 0.304 | 0.301 | 2.542 | 2.549 | yes |
| SAPI 5 | Mike | 0.759 | 0.762 | 1.00x | 0.809 | 0.772 | 2.802 | 2.811 | yes |
| SAPI 5 | Mary | 0.741 | 0.732 | 1.01x | 0.747 | 0.743 | 2.607 | 2.588 | yes |
| Anna | Anna | 1.871 | 1.879 | 1.00x | 1.908 | 1.935 | 14.856 | 14.927 | yes |
| OneCore | David | 0.821 | 0.856 | 0.96x* | 0.877 | 0.909 | 2.917 | 3.011 | yes |
| OneCore | Zira | 3.609 | 0.993 | **3.63x** | 3.711 | 1.065 | 3.723 | 3.714 | yes |
| OneCore | Mark | 3.609 | 0.980 | **3.68x** | 3.700 | 1.021 | 3.723 | 3.725 | yes |
| OneCore | Eva (neural) | 40.218 | 22.198 | **1.81x** | 49.361 | 22.629 | 40.312 | 25.618 | yes |
| OneCore | Sarah (neural) | 18.328 | 14.006 | **1.31x** | 19.188 | 14.306 | 18.449 | 17.987 | yes |
| OneCore | Matilda (neural) | 16.351 | 12.261 | **1.33x** | 16.687 | 14.137 | 16.470 | 14.862 | yes |
| OneCore | George | 3.825 | 0.991 | **3.86x** | 4.171 | 1.111 | 3.941 | 3.945 | yes |
| OneCore | Susan | 4.057 | 1.061 | **3.82x** | 4.153 | 1.091 | 4.189 | 4.197 | yes |
| OneCore | Hazel | 0.894 | 0.898 | 1.00x | 0.911 | 0.910 | 3.094 | 3.112 | yes |
| OneCore | James | 0.826 | 0.820 | 1.01x | 0.843 | 0.845 | 2.924 | 2.927 | yes |
| OneCore | Linda | 0.820 | 0.816 | 1.00x | 0.834 | 0.826 | 2.820 | 2.825 | yes |
| OneCore | Richard | 0.793 | 0.794 | 1.00x | 0.809 | 0.809 | 2.761 | 2.769 | yes |
| OneCore | Catherine | 0.848 | 0.851 | 1.00x | 0.870 | 0.872 | 2.930 | 2.940 | yes |

\*David's path was not changed; 0.821 vs 0.856 ms is shared-VM noise (repeated runs vary by
several percent around 0.82 ms).

Engine handle open (`open_ms`, once per voice, before any utterance): about 6–13 ms on this
sandbox (OneCore about 10–13 ms, Anna about 6 ms, SAPI 4 about 3.5–7 ms, SAPI 5 about
1.2 ms). The Android service already opens the saved voice at start-up and the selected
voice in `onLoadVoice`, so the first utterance does not pay this.

### Fidelity proof (native)

For all 20 voices above, baseline and final produced:

* the same number of samples per utterance,
* the same per-utterance PCM digest, and
* the same `all_digest` over the identical 20-call sequence.

SAPI 4 and SAPI 5 voices are intentionally non-deterministic across successive calls
(their RNG state continues), so their per-round digest changes between rounds; the
sequence digest `all_digest` and baseline/final digests are still bit-for-bit identical.
Anna and OneCore voices are stable per call, and their digests are identical.

## Android pipeline (JVM, fake native engines)

Baseline was already close to zero cost; no Kotlin logic change was kept because nothing
measured was worth changing. Two runs of `bench/jvm/run_jvm_bench.sh` (100 measured
utterances after 40 warm-ups):

| Metric | Run 1 | Run 2 |
|---|---:|---:|
| Text in -> `callback.start()` median (ms) | 0.102 | 0.075 |
| Text in -> first `audioAvailable()` median (ms) | 0.103 | 0.077 |
| Text in -> first `audioAvailable()` p95 (ms) | 0.405 | 0.247 |
| Text in -> `done()` median (ms) | 0.164 | 0.142 |
| 30-char text, 1 chunk, `StreamingText.forEachChunk` median (µs) | 0.9 (earlier run) | — |
| 800+ char text, 12 chunks, `forEachChunk` median (µs) | 11.70 | 11.88 |

The Kotlin layer (text chunking, worker queue, pull chunking, callbacks) adds about
**0.08–0.10 ms** to first audio with an instant engine. The measured pipeline is not the
bottleneck; on a device, real binder IPC and `AudioTrack` start are additional platform
costs that cannot be measured in this sandbox.

## What changed and why it is safe

1. **OneCore synthetic voices (Zira, Mark, George, Susan) stream per synthesis block.**
   `engine/zb_synth_int.c` now vocodes one LSF chunk at a time and pushes each wave block
   to the sink immediately (`zb_wave_add_blocks`, `zb_silence_zero_range`), instead of
   building the whole utterance's wave first. First audio drops from ~3.6–4.1 ms to
   ~1.0 ms; total time is unchanged. Every block uses the same state and per-block
   silence zeroing is the same range as the whole-buffer pass, so PCM is identical.
2. **OneCore neural voices (Eva, Sarah, Matilda) stream vocoding/wave blocks.**
   `engine/zb_vocoder.c` generalizes `ZbVocRun` to explicit LSF order and multi-band
   excitation (`zb_voc_begin_mbe`); `engine/eva_voice.c` now feeds the first phone block
   to the wave stage and sink as soon as the network has produced the utterance frames,
   instead of waiting for every frame to be vocoded and wave-processed. First audio drops
   by ~3–4 ms for all three voices; the network itself still runs over the whole
   utterance first because LSTM/MLPG dependencies require it.
3. **Exact SIMD integer dot products for the neural networks.**
   `engine/eva_nn.c` adds SSE2, NEON and runtime-dispatched AVX2 (x86 only when the CPU
   reports AVX2; ARM uses NEON; otherwise scalar) integer dot products for int8/int16
   layers, with the quantized int8 input pre-expanded to int16 for the AVX2 path.
   Integer addition is associative and int16 products wrap identically, so results are
   bit-exact (this is also checked by a host test). Eva drops from ~40.2 ms to ~22.2 ms.
4. **Tests:** added `engine/tests/zb_voc_stream_host_test.c` (block-by-block float
   vocoder equals one-call pass for order 40/24 and multi-band/plain excitation) and
   `engine/tests/eva_dot_host_test.c` (SIMD dot products equal scalar reference); both are
   wired into `.github/workflows/android.yml`.

## Tried and rejected

* **Fast-math or FP-contraction flags** (`-ffast-math`, etc.): would change floating-point
  rounding and therefore PCM. Not used; build keeps `-ffp-contract=off -fno-fast-math`.
* **Moving `callback.start()` before the first audio pull** (to overlap AudioTrack setup
  with synthesis): if the engine fails before its first PCM block, the system fallback
  engine needs to call `start()` with its own sample rate. Pre-starting would either break
  fallback or send fallback audio at the wrong rate, so it was not kept. It also cannot be
  measured without a real `AudioTrack`.
* **Parallelising `lin_fwd` across threads or re-laying weights**: the neural network is
  memory-bandwidth bound and its LSTM layers are sequential; thread overhead per layer
  would hurt the sub-millisecond first blocks. Not kept.
* **Replacing the int16 dot product with the scalar loop**: measured 21.6 ms for Sarah vs
  18.4 ms with SIMD; rejected. Unrolling the int8 AVX2 loop with two accumulators was also
  neutral/slightly slower for Eva and was reverted.
* **Kotlin pipeline changes**: the measured JVM overhead is ~0.08–0.10 ms; there was no
  measurable cost left to remove safely.

## What is left before "as fast as physically possible"

* SAPI 5 (~0.30 ms), SAPI 4 (~1.05 ms), Anna (~1.88 ms) and OneCore HMM/synthetic
  (~0.8–1.0 ms) now deliver first PCM at the first synthesis block or first phone; the
  remaining time is the engine's own first-block synthesis.
* Neural voices need the whole-utterance network pass before the first frame (duration,
  LSTM state and MLPG smoothing are utterance-wide). Eva is now ~22 ms, Sarah ~14 ms,
  Matilda ~12 ms on this sandbox; the remaining cost is the sequential network weight
  stream (memory-bandwidth bound). Further gains would need a different model or
  approximation, which would change output.
* Real device `AudioTrack`/binder latency is still unmeasured here.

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
BIN_DIR=/tmp/sapidroid-bench ROUNDS=20 TEXT="Hello, this is a latency test." \
  sh bench/run_engines.sh

# JVM pipeline harness (needs JDK 17 and kotlinc; this run used /tmp/jdk and /tmp/kotlinc/kotlinc).
JAVA_HOME=/path/to/jdk17 KOTLIN_HOME=/path/to/kotlinc \
  sh bench/jvm/run_jvm_bench.sh
```

To reproduce the baseline, extract the tree at the commit before these changes and copy
`bench/` into it, then run the same `build_engines.sh` with a different `BENCH_OUT`.
