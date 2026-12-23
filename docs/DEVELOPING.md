# Developing SapiDroid

This guide is for someone opening the repository for the first time. It covers
what is where, how to build it, how to run the tests, and how to poke at a
running engine. For how the pieces fit together, read
[ARCHITECTURE.md](ARCHITECTURE.md) first.

## What you need

- **JDK 17.** Android Gradle Plugin 8.5.2 is built for JDK 17; newer JDKs fail
  the build. The full Windows walk-through, including `JAVA_HOME`, is in the
  README.
- **Android SDK** with platform 34, build-tools 34.0.0, NDK 28.0.13004108 and
  CMake 3.22.1 — the versions `app/build.gradle.kts` pins.
- **No voice data.** Microsoft's voice files are not in this repository and must
  not be added to it. The app downloads them at the user's request, into its own
  private storage; the README explains where each set comes from.

## Build and install

```bash
./gradlew :app:assembleDebug           # app/build/outputs/apk/debug/app-debug.apk
adb install -r app/build/outputs/apk/debug/app-debug.apk
```

On Windows use `.\gradlew.bat`. Debug builds are signed with a per-machine key,
so a copy installed from someone else's build needs `adb uninstall` first —
which also deletes its downloaded voices.

The first build compiles all four native engines and takes several minutes. The
APK contains `arm64-v8a` and `armeabi-v7a`; `x86_64` is added only when you pass
`-PemulatorTests`.

## Repository map

```
app/src/main/java/org/sapidroid/tts/   Kotlin: TTS service, worker, catalogue, downloads
app/src/main/aidl/…/IZiraWorker.aidl   the service-to-worker binder contract
app/src/main/cpp/                      JNI wrappers, Anna and SAPI 5 engines, vendored SAPI 4
engine/                                OneCore engine (David, Zira, Mark, …)
app/src/test/java/                     JVM unit tests
app/src/test/native/                   native host tests and one small JVM/native harness
app/src/androidTest/java/              instrumentation tests (run on an emulator)
engine/tests/                          native host tests for the OneCore engine
.github/workflows/android.yml          CI: build, host tests, emulator and opt-in profile jobs
```

A rough reading order for the Kotlin side: `SapiDroidService.kt` (what Android
sees) → `IZiraWorker.aidl` (the contract) → `SapiDroidWorkerService.kt` (the
engine process) → `VoiceCatalog.kt` (which voices exist) → `DeviceStorage.kt`.

## Tests

There are three kinds, and CI runs all of them.

**JVM unit tests** — fast, no device needed:

```bash
./gradlew :app:testDebugUnitTest
```

They cover text splitting, speech-rate mapping, catalog/voice selection, worker
retry rules, the cabinet extractor, install/download validation and voice-file
checks (`StreamingTextTest`, `SpeechRatesTest`, `VoiceSelectionTest`,
`WorkerRetryTest`, `CabExtractorTest`, `VoiceDataCheckTest`, `DownloadCheckTest`).
The benchmark report parser has its own unit tests: `python3 bench/test_report.py`.

**Native host tests** — the engines compiled on the host with small synthetic
harnesses. The canonical commands are the `Test native engine fast paths` and
`Test JNI PCM streaming` steps in `.github/workflows/android.yml`; copy the
`cc` line for the test you are interested in from there. They are ordinary C,
for example:

```bash
cc -std=c99 -O2 -Iapp/src/main/cpp/sapi4/src -Iapp/src/main/cpp/sapi4/port \
  -ffunction-sections -fdata-sections app/src/test/native/sapi4_queue_test.c \
  -Wl,--gc-sections -lm -pthread -o /tmp/sapi4_queue_test
/tmp/sapi4_queue_test
```

Several of them need a specific compile mode to be meaningful: the PCM test is
built twice (native-endian and with `__BYTE_ORDER__` undefined, to exercise the
portable path), and the cancellation test is built with
`-ffp-contract=off -fno-fast-math` because that is how the engine ships.

**Instrumentation tests** — Android TTS plumbing, worker drain, fallback and
storage, run on an emulator:

```bash
./gradlew :app:connectedDebugAndroidTest -PemulatorTests
```

`TestSpeechService.java` is a stub engine the fallback tests point at, so they do
not need a real second engine installed.

## CI

`.github/workflows/android.yml` has four jobs:

- **build** — compiles and runs the native host tests and JNI PCM tests, then
  `:app:testDebugUnitTest :app:assembleDebug` and the profiling APK build, and
  uploads both artifacts. It runs on every push and pull request and does not
  need an emulator.
- **fallback-on-emulator** — boots an API 34 x86_64 AVD and runs
  `connectedDebugAndroidTest -PemulatorTests`.
- **profile-on-emulator** — opt-in only (Actions dispatch or `[profile-run]` in
  a commit message). It boots an x86_64 AVD, lets the app download real voice
  data, profiles David and SAPI 5 Sam, and uploads the profile file and logs.
- **profile-report** — waits for `profile-on-emulator` and prints the profile
  tables at the top of a clean log.

A green build job means the project compiles everywhere; it does not mean the
speech sounds right. Nobody on CI has Microsoft's voice data, so real-voice
output is verified by hand on a device.

## Poking at a running engine

Logcat tags, all under `adb logcat`:

| Tag | What it shows |
| --- | --- |
| `SapiDroid` | synthesis requests, default-voice resolution, worker failures |
| `SapiDroidWorker` | voice opening, request handling, cancellation, retirement |
| `SapiDroidWorkers` | binder lifecycle between service and worker process |
| `SapiDroidStorage` | Direct Boot migration |
| `SapiDroidFallback` | borrowing another TTS engine |
| `SapiDroidData` | voice-data downloads and extraction |
| `SapiDroidUi` | settings screen and debug-intent handling |

Debug builds accept intents that skip the UI:

```bash
# Speak a line on launch, optionally with a specific voice
adb shell am start -n org.sapidroid.tts/.MainActivity \
  --es autospeak "Testing one two three" --es voice "Zira (OneCore)"

# Run a voice-data download directly
adb shell am start -n org.sapidroid.tts/.MainActivity --es getdata sapi5
adb shell am start -n org.sapidroid.tts/.MainActivity --es getdata onecore --es voice George
```

Text beginning with `$HANG` makes a debug worker sleep for two minutes, which is
the easiest way to see a wedged worker get retired and replaced. Synthesis logs
(`synth start`, `request done voice=… frames=… sr=…`) are written at debug level,
so `adb shell setprop log.tag.SapiDroid DEBUG` turns them on.

## Common tasks

**Add a voice to an existing engine.** Add a `VoiceCatalog.Info` entry with the
engine, the engine's internal name, a label and a locale. If it comes from
Sapple's bundle, add a `OneCorePacks.Pack`; that is also where the bundle's
prefix (`M1033…`, `M2057…`, `M3081…`, `M4105…`) is mapped. Check that the
`installed()` file list still matches what the engine needs.

**Add an engine family.** You need: the C sources in `app/src/main/cpp/`, a JNI
wrapper, the sources and include paths in `CMakeLists.txt`, a Kotlin `external`
object like `NativeZira.kt`, a `VoiceCatalog.Engine` value with an `Info` list,
a files-on-disk check in `VoiceCatalog.InstalledData`, and cases in
`SapiDroidWorkerService` for opening, synthesizing, cancelling and reporting the
sample rate.

**Change how text is split.** `StreamingText.kt` — only sentence boundaries,
newlines, a 20-character minimum and a 450-character hard limit are used today.
`StreamingTextTest.kt` pins the behaviour, including surrogate pairs.

**Touch the native code.** Keep the output format (mono, 16-bit, little-endian,
one of the engine's own sample rates) and keep the cancellation checks between
units. Do not add fast-math or floating-point contraction flags to the OneCore
build; bit-exactness depends on them being off.

**Cut a release.** The release is built and published by
`.github/workflows/release.yml`. Bump `versionCode` and `versionName` in
`app/build.gradle.kts` (a local build uses them; the workflow overrides both
from the tag), write the notes in `docs/releases/<tag>.md` (the workflow copies
that file into the release body when it exists), make sure CI is green, then
push a tag:

```bash
git tag v0.11.0
git push origin v0.11.0
```

The workflow decodes the release keystore from repository secrets, builds
`:app:assembleRelease` with `-PabiSplits` (one APK per ABI plus a universal
APK), sets `versionName` to the tag without its `v` and `versionCode` to the
commit count, checks each APK's signing certificate, and attaches the APKs to
the GitHub release for that tag. `workflow_dispatch` rebuilds an existing tag.

It needs these repository secrets (Settings → Secrets and variables → Actions):

| Secret | What it is |
| --- | --- |
| `KEYSTORE_BASE64` | the release keystore, base64-encoded |
| `KEYSTORE_PASSWORD` | the keystore password |
| `KEY_ALIAS` | the key alias inside it |
| `KEY_PASSWORD` | the key password |
| `EXPECTED_CERT_SHA256` | optional: the certificate's SHA-256, so a wrong keystore fails the build |

Every release must use the same key as the previous one: a build signed with a
different key has to be installed after an uninstall, and uninstalling deletes
the user's voice data. That is what `EXPECTED_CERT_SHA256` guards; set it once
to the certificate of the first release and the workflow refuses anything else.
The ABI splits keep each download to the single architecture the phone uses,
with a universal APK for anyone who is unsure.

## Benchmarking the engines

`sh bench/run.sh` clones the original `devinprater/SapiDroid` into `/tmp` and builds three variants
with the same compiler: the original at the `-O2` it shipped with, the original at this repository's
flags (`-O3 -fno-math-errno`), and this repository. It measures 43 kernels across all four engines
(every DSP leaf, the LPC/LSF stages, both post-filters, the FFTs, the transcendental emulations, the
voice effects, the OneCore MLPG, Sonics and the vocoder) and prints ns per sample or per call with an FNV digest of
each output, so the report shows whether the three builds agree bit for bit. Nothing is written
inside the repository.

Read the numbers with these caveats, all of which have bitten this work:

- **Only a paired A/B proves a change.** The clock on a shared machine moves between states about
  10% apart and code placement shifts timings by a similar amount, so the same source can read
  376 ns in one build and 393 ns in another. The runner interleaves the variants and the report uses
the median, but a single-kernel change still needs a dedicated before/after build run alternately
  (15 rounds is enough to settle a 5% effect).
- **A compiler flag change is not a code change.** Several of the largest ratios in the report are
  `-O2` versus `-O3` on unchanged source (Anna's FIR, OneCore's Sonic, SAPI 4's scaling loops).
  Keep the two columns apart when deciding what to fix.
- **Kernel time is not speech time.** The per-sample vocoders cost roughly 0.5 ms per second of
  audio, so a 10% kernel win is invisible next to frontend parsing, voice-data reads and the JNI
  round trip. Measure those before claiming an end-to-end improvement.
- The host numbers come from x86-64 GCC; the app is Clang for ARM. They compare code fairly, they
  are not device timings.

`bench/report.py` has its own unit tests: run `python3 -m unittest bench/test_report.py` after changing the report format.

`bench/latency_bench.c` is the end-to-end counterpart: it opens a real voice pack, runs one sentence
through the same stages `speak_piece` runs, and prints the time from the engine call to the first
`write()` (its model of `speak:first_pcm`) followed by a table that splits the one-call pipeline into
frontend, predictors, vocoder and waveform stages. It needs voice data — pass the folder holding
`M1033<Voice>.APM`, `M1033<Voice>.INI` and `MSTTSLocENUs.dat` — so it is not part of CI; build it as
its header describes and compare two binaries by running them alternately, like the kernel A/B.

The OneCore frontend has its own benchmark, because it needs a sentence rather than a voice pack:
`bench/zf2_bench.c` builds a synthetic word/syllable/phone tree, runs `zf2_features` over it and
prints ns per phone. Its output is *not* compared with the original: this fork deliberately resolves
`Phone.Syllable.Word.FwPosInIP`/`BwPosInSentence` against word indices (the decomp read a phrase
index as a word index) and maps phone ids for the en-GB/en-AU sets, so the columns differ by design.

## Profiling on a device

Kernel timings come from `bench/run.sh`; the user-visible milliseconds come from a profile build:

```
./gradlew assembleDebug -Pprofile
adb install -r app/build/outputs/apk/debug/app-debug.apk
```

`-Pprofile` defines `SAPIDROID_PROFILE` for the native build (see `app/src/main/cpp/CMakeLists.txt`)
and sets `BuildConfig.PROFILE` for Kotlin. Without it every instrumentation site compiles to
nothing, so release builds are untouched.

Profiling needs real voice data on the device. A bare emulator, like every CI runner (see **CI**
below), has none: `load:voice` fails there with "voice data missing" and there is nothing to
measure. Use the phone that already has the voices, or an emulator into which the packs were
installed through the app's own download buttons.

Speak a few sentences with each voice you care about, then take the numbers off the device:

- in the app: **Export profile log** (profile builds only) opens the share sheet with the whole log;
- over USB: `adb pull /sdcard/Android/data/org.sapidroid.tts/files/profile/profiling.txt`;
- live: `adb logcat -s SapiDroidProf`.

The file is those tables appended in order, one per request, each headed by the voice and engine
that produced it:

```
=== profile voice=David engine=ONECORE #7 (9 points, ms of accumulated time)
```

It rotates to `profiling.txt.1` at 1 MB so a long session does not fill storage.

There is exactly one table per request: `onSynthesizeText` empties it on entry and prints it when
the request ends, so counts and totals describe that request alone. The engine runs in its own
process, so the rows it collects (`load:voice`, `speak:*`, `jni:pcm_copy`, `audio:queue_push`) are
handed over by `IZiraWorker.profileTake()` as each chunk finishes and folded into the service's
table; both halves are then ranked together. A request that speaks several chunks adds them up
(the count column shows how many samples went into a row). Rows the engine collected outside any
request — a voice prewarm, a `probe` — are dropped when the first chunk starts, so they cannot be
blamed on the wrong request. The table is one per process, so two requests overlapping in the same
process would be summed into one table; the worker admits one utterance at a time, which keeps that
rare for the engine rows. One request looks like:

```
=== profile request #4 (9 points, ms of accumulated time)
point                    count   total ms     avg us     max us   Mbytes
speak:call                   3      182.400    60800.0    102400.0        -
speak:first_pcm              3       41.900    13966.7     20100.0        -
audio:deliver              214       38.700      180.8     10400.0        -
audio:pull                 215       12.400       57.7        900.0        -
load:voice                   1        9.800     9800.0       9800.0        -
tts:start                    1        6.100     6100.0       6100.0        -
jni:pcm_copy               214        4.100       19.2        120.0     0.44
audio:queue_push           214        1.900        8.9        260.0        -
speak:text                   3        0.300      100.0        200.0        -
```

What each row is (count, total, average and worst sample per row):

- `load:voice` — opening the voice (parsing the pack). Only paid by a request that had to open it;
  the worker keeps voices open, so most requests show 0 or no row at all.
- `speak:text` — decoding the text argument into UTF-8/CP1252, once per chunk.
- `speak:first_pcm` — engine call start to the first PCM block reaching the sink: frontend plus the
  work the engine has to do before it can emit a block, the closest thing to "time before sound",
  once per chunk. The OneCore float path (David) now writes one synthesis block at a time, so this
  no longer contains every later block of the sentence; SAPI 4, SAPI 5, Anna and the OneCore
  fixed-point path (Zira, Mark) still hand over the whole utterance at once.
- `speak:call` — the engine call itself, wall clock, once per chunk. It contains
  `jni:pcm_copy` and `audio:queue_push`, and includes the time it spends blocked on a full queue,
  so compare it with `audio:queue_push` to see how much is synthesis and how much is the engine
  running ahead of playback.
- `jni:pcm_copy` — `NewByteArray` plus the sample copy into the JVM (Mbytes shows throughput).
- `audio:queue_push` — the sink call, the producer side of the Kotlin queue; it blocks when the
  queue is full.
- `audio:pull` — the consumer side in the service process: binder round trip plus the copy out of
  the queue, including the wait for the first audio.
- `audio:deliver` — `callback.audioAvailable`, i.e. handing samples to the platform; large values
  here mean the platform is not taking samples as fast as we produce them.
- `tts:start` — `callback.start`, once per request.

Rows nest, so do not add them up: `speak:call` already contains `jni:pcm_copy` and
`audio:queue_push`, and `audio:pull`/`audio:deliver`/`tts:start` happen outside it. Read the table
as "which row is biggest", then compare `speak:call` with `audio:queue_push` before concluding the
engine is slow.

Profiling builds are slower than release ones and print per request, so use them for attribution,
not for measuring absolute throughput.

## Gotchas

- **Voice data is not source.** Never commit `.vce`, `.spd`, `M1033*` files or
  Microsoft installers, and do not add them to an APK.
- **Do not bind the worker from the main thread.** `SapiDroidWorkers.acquire`
  checks for it deliberately; the bind also times out after 20 s.
- **Direct Boot.** Anything the engine reads during synthesis must live in
  device-protected storage (`DeviceStorage.context()`), or it disappears on the
  lock screen.
- **Cancellation is cooperative.** `cancel()` asks the engine to stop; only
  `shutdown()` (which kills the worker process) stops a call that will not
  return. Do not add `Thread.interrupt()`-style fixes inside native code.
- **One request at a time.** The worker has one synthesis thread and a 512 KiB
  audio queue. Anything that streams audio must drain the queue or the
  synthesizer blocks.
