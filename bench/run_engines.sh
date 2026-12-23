#!/bin/sh
# Build and run the native latency benchmark for every engine family and voice.
# Voice data is the user's own (not in this repo); point these at the folders that hold it:
#   TTS_BENCH_SAPI4_DIR  <dir with msttssyn.dll, *.vce, *.cfg>
#   TTS_BENCH_SAPI5_DIR  <dir with Sam.spd, Sam.sdf, ...>
#   TTS_BENCH_ANNA_DIR   <dir with M1033DSK.*>
#   TTS_BENCH_ONECORE_DIR <dir with M1033<Voice>.APM/.INI and MSTTSLocEnUS.dat>
# Usage: sh bench/run_engines.sh > results.jsonl
#   ROUNDS=15 (default), TEXT="...", BIN_DIR=/tmp/sapidroid-bench (default; built if missing)
set -eu
ROOT=$(cd "$(dirname "$0")/.." && pwd)
BIN=${BIN_DIR:-${TMPDIR:-/tmp}/sapidroid-bench}
ROUNDS=${ROUNDS:-15}
TEXT=${TEXT:-"Hello, this is a latency test."}
missing=0
for engine in sapi4 sapi5 anna onecore; do
  [ -x "$BIN/tts_bench_$engine" ] || missing=1
done
if [ "$missing" = 1 ]; then
  BENCH_OUT="$BIN" sh "$ROOT/bench/build_engines.sh" >&2
fi

run() { # engine voice
  engine=$1 voice=$2
  env \
    TTS_BENCH_SAPI4_DIR="${TTS_BENCH_SAPI4_DIR:-/tmp/sd-voices/sapi4}" \
    TTS_BENCH_SAPI5_DIR="${TTS_BENCH_SAPI5_DIR:-/tmp/sd-voices/sapi5}" \
    TTS_BENCH_ANNA_DIR="${TTS_BENCH_ANNA_DIR:-/tmp/sd-voices/anna}" \
    TTS_BENCH_ONECORE_DIR="${TTS_BENCH_ONECORE_DIR:-/tmp/sd-voices/voice}" \
    "$BIN/tts_bench_$engine" "$voice" "$TEXT" "$ROUNDS"
}

for v in Sam Mike Mary; do printf '%s\t%s\t' sapi4 "$v"; run sapi4 "$v"; done
for v in Sam Mike Mary; do printf '%s\t%s\t' sapi5 "$v"; run sapi5 "$v"; done
printf '%s\t%s\t' anna Anna; run anna Anna
for v in David Zira Mark Eva Sarah Matilda George Susan Hazel James Linda Richard Catherine; do
  printf '%s\t%s\t' onecore "$v"; run onecore "$v"
done
