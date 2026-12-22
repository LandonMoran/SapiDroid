#!/bin/sh
# Build and run the JVM pipeline benchmark. Uses the real SapiDroidService and SapiDroidWorkerService
# with the Android boundary faked (see bench/jvm/stubs), so thread handoff, the worker audio queue,
# pull chunking and the TTS callback path are measured on a plain JVM.
#
# Needs JDK 17 and kotlinc on PATH or in JAVA_HOME/KOTLIN_HOME:
#   JAVA_HOME=/tmp/jdk KOTLIN_HOME=/tmp/kotlinc/kotlinc sh bench/jvm/run_jvm_bench.sh
set -eu
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
JAVA_HOME=${JAVA_HOME:-/tmp/jdk}
KOTLIN_HOME=${KOTLIN_HOME:-/tmp/kotlinc/kotlinc}
OUT=${BENCH_OUT:-${TMPDIR:-/tmp}/sapidroid-jvm-bench}
mkdir -p "$OUT"
"$JAVA_HOME/bin/java" -version 2>&1 | head -1 >&2

STUBS=$(find "$ROOT/bench/jvm/stubs" -name '*.java')
rm -rf "$OUT/javastubs"; mkdir -p "$OUT/javastubs"
"$JAVA_HOME/bin/javac" -d "$OUT/javastubs" $STUBS

"$KOTLIN_HOME/bin/kotlinc" -nowarn -jvm-target 17 -cp "$OUT/javastubs" -d "$OUT/classes.jar" \
  "$ROOT/bench/jvm/stubs/org/sapidroid/tts/Stubs.kt" \
  "$ROOT/app/src/main/java/org/sapidroid/tts/StreamingText.kt" \
  "$ROOT/app/src/main/java/org/sapidroid/tts/SpeechRates.kt" \
  "$ROOT/app/src/main/java/org/sapidroid/tts/PcmSink.kt" \
  "$ROOT/app/src/main/java/org/sapidroid/tts/WorkerRetry.kt" \
  "$ROOT/app/src/main/java/org/sapidroid/tts/SapiDroidWorkerService.kt" \
  "$ROOT/app/src/main/java/org/sapidroid/tts/SapiDroidService.kt" \
  "$ROOT/bench/jvm/PipelineBench.kt" >&2
"$JAVA_HOME/bin/java" -cp "$OUT/classes.jar:$OUT/javastubs:$KOTLIN_HOME/lib/kotlin-stdlib.jar" PipelineBenchKt
