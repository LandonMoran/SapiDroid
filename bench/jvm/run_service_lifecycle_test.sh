#!/bin/sh
# Run the JVM service lifecycle regression test with the Android boundary faked.
# Needs JDK 17 and kotlinc on PATH or in JAVA_HOME/KOTLIN_HOME.
set -eu
ROOT=$(cd "$(dirname "$0")/../.." && pwd)
JAVA_HOME=${JAVA_HOME:-/tmp/jdk}
KOTLIN_HOME=${KOTLIN_HOME:-/tmp/kotlinc/kotlinc}
OUT=${TEST_OUT:-${TMPDIR:-/tmp}/sapidroid-service-test}
mkdir -p "$OUT/stubs"
STUBS=$(find "$ROOT/bench/jvm/stubs" -name '*.java')
"$JAVA_HOME/bin/javac" -d "$OUT/stubs" $STUBS
"$KOTLIN_HOME/bin/kotlinc" -jvm-target 17 -cp "$OUT/stubs" -d "$OUT/classes.jar" \
  "$ROOT/bench/jvm/stubs/org/sapidroid/tts/Stubs.kt" \
  "$ROOT/app/src/main/java/org/sapidroid/tts/StreamingText.kt" \
  "$ROOT/app/src/main/java/org/sapidroid/tts/SpeechRates.kt" \
  "$ROOT/app/src/main/java/org/sapidroid/tts/PcmSink.kt" \
  "$ROOT/app/src/main/java/org/sapidroid/tts/WorkerRetry.kt" \
  "$ROOT/app/src/main/java/org/sapidroid/tts/SapiDroidWorkerService.kt" \
  "$ROOT/app/src/main/java/org/sapidroid/tts/SapiDroidService.kt" \
  "$ROOT/bench/jvm/ServiceLifecycleTest.kt" >&2
"$JAVA_HOME/bin/java" -cp "$OUT/classes.jar:$OUT/stubs:$KOTLIN_HOME/lib/kotlin-stdlib.jar" ServiceLifecycleTestKt
