#!/bin/sh
# Build the host benchmark harness for all four engine families.
# Output: /tmp/sapidroid-bench/tts_bench_{sapi4,sapi5,anna,onecore}
set -eu
ROOT=$(cd "$(dirname "$0")/.." && pwd)
OUT=${BENCH_OUT:-${TMPDIR:-/tmp}/sapidroid-bench}
CC=${CC:-cc}
mkdir -p "$OUT"

FLAGS="-std=c99 -O3 -fno-math-errno -ffp-contract=off -fno-fast-math -fno-finite-math-only -D_DEFAULT_SOURCE -Wno-unused-parameter"

# SAPI 4
$CC $FLAGS -DTTS_ENGINE_SAPI4 \
  -I"$ROOT/app/src/main/cpp/sapi4/lib" -I"$ROOT/app/src/main/cpp/sapi4/src" -I"$ROOT/app/src/main/cpp/sapi4/port" \
  "$ROOT/bench/tts_bench.c" "$ROOT"/app/src/main/cpp/sapi4/src/*.c \
  "$ROOT/app/src/main/cpp/sapi4/lib/sapi4tts.c" "$ROOT/app/src/main/cpp/sapi4/lib/stubs.c" \
  "$ROOT/app/src/main/cpp/sapi4/port/dllimage.c" -lm -pthread -o "$OUT/tts_bench_sapi4"

# SAPI 5
$CC $FLAGS -DTTS_ENGINE_SAPI5 \
  -I"$ROOT/app/src/main/cpp/sapi5" \
  "$ROOT/bench/tts_bench.c" \
  "$ROOT/app/src/main/cpp/sapi5/sam.c" "$ROOT/app/src/main/cpp/sapi5/sam_lex.c" \
  "$ROOT/app/src/main/cpp/sapi5/sam_morph.c" "$ROOT/app/src/main/cpp/sapi5/sam_pos.c" \
  "$ROOT/app/src/main/cpp/sapi5/sam_norm.c" "$ROOT/app/src/main/cpp/sapi5/sam_front.c" \
  "$ROOT/app/src/main/cpp/sapi5/sam4fx.c" "$ROOT/app/src/main/cpp/sapi5/sam_tts.c" \
  -lm -o "$OUT/tts_bench_sapi5"

# Anna
$CC $FLAGS -DTTS_ENGINE_ANNA \
  -I"$ROOT/app/src/main/cpp/anna" \
  "$ROOT/bench/tts_bench.c" \
  "$ROOT/app/src/main/cpp/anna/anna_tts.c" "$ROOT/app/src/main/cpp/anna/anna_voice.c" \
  "$ROOT/app/src/main/cpp/anna/anna_render.c" "$ROOT/app/src/main/cpp/anna/anna_dec_wmav.c" \
  "$ROOT/app/src/main/cpp/anna/anna_norm.c" "$ROOT/app/src/main/cpp/anna/anna_lex.c" \
  "$ROOT/app/src/main/cpp/anna/anna_lts.c" "$ROOT/app/src/main/cpp/anna/anna_morph.c" \
  "$ROOT/app/src/main/cpp/anna/anna_pos.c" "$ROOT/app/src/main/cpp/anna/anna_prosody.c" \
  "$ROOT/app/src/main/cpp/anna/anna_units.c" \
  -lm -o "$OUT/tts_bench_anna"

# OneCore
$CC $FLAGS -DTTS_ENGINE_ONECORE \
  -I"$ROOT/engine" \
  "$ROOT/bench/tts_bench.c" "$ROOT"/engine/zira_tts.c "$ROOT"/engine/zf1_*.c \
  "$ROOT"/engine/zf2_*.c "$ROOT/engine/zb_apm.c" "$ROOT/engine/zb_dur.c" \
  "$ROOT/engine/zb_mlpg.c" "$ROOT/engine/zb_vocoder.c" "$ROOT/engine/zb_vocoder_int.c" \
  "$ROOT/engine/zb_synth.c" "$ROOT/engine/zb_synth_int.c" "$ROOT/engine/zb_io.c" \
  "$ROOT/engine/zb_sonic.c" "$ROOT/engine/zb_wave.c" "$ROOT/engine/zb_ratechg.c" \
  "$ROOT/engine/eva_nn.c" "$ROOT/engine/eva_voice.c" "$ROOT/engine/eva_crf.c" \
  -lm -pthread -o "$OUT/tts_bench_onecore"

echo "built into $OUT"
