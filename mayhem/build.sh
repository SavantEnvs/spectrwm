#!/usr/bin/env bash
# mayhem/build.sh — spectrwm fuzz harnesses + selftest.
# spectrwm is a single TU (spectrwm.c); each harness #includes it (main renamed), so the whole
# window manager is compiled with the sanitizer + coverage flags in the harness's TU.
set -euo pipefail
[ -n "${SOURCE_DATE_EPOCH:-}" ] || unset SOURCE_DATE_EPOCH
: "${SANITIZER_FLAGS=-fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer}"
: "${DEBUG_FLAGS:=-g -gdwarf-3}"
: "${CC:=clang}" ; : "${CXX:=clang++}" ; : "${LIB_FUZZING_ENGINE:=-fsanitize=fuzzer}"
: "${MAYHEM_JOBS:=$(nproc)}"
: "${COVERAGE_FLAGS=}"
export SANITIZER_FLAGS DEBUG_FLAGS CC CXX LIB_FUZZING_ENGINE MAYHEM_JOBS COVERAGE_FLAGS
cd "$SRC"

OUT="$SRC/mayhem/build"
mkdir -p "$OUT"
PKGS="libbsd-overlay x11 x11-xcb xcb-icccm xcb-keysyms xcb-randr xcb-util xcb-xinput xcb-xtest xcursor fontconfig xft"
CPPFLAGS="-I$SRC/linux -I$SRC/mayhem/harnesses -D_GNU_SOURCE -DSWM_LIB=\"/usr/local/lib/libswmhack.so.0.0\" $(pkg-config --cflags $PKGS)"
LIBS="$(pkg-config --libs $PKGS)"
COV="-fsanitize=fuzzer-no-link"

$CXX $SANITIZER_FLAGS $DEBUG_FLAGS -c "$SRC/mayhem/lsan_off.cc" -o "$OUT/lsan_off.o"
$CC $SANITIZER_FLAGS $DEBUG_FLAGS -c "$STANDALONE_FUZZ_MAIN" -o "$OUT/standalone_main.o"

for h in conf bar client; do
  # shellcheck disable=SC2086
  $CC -std=gnu99 -O1 $COV $SANITIZER_FLAGS $DEBUG_FLAGS $CPPFLAGS -c \
      "$SRC/mayhem/harnesses/fuzz_$h.c" -o "$OUT/fuzz_$h.o"
  # shellcheck disable=SC2086
  $CXX $SANITIZER_FLAGS $DEBUG_FLAGS $LIB_FUZZING_ENGINE "$OUT/fuzz_$h.o" "$OUT/lsan_off.o" \
      $LIBS -o "/mayhem/fuzz_$h"
  # shellcheck disable=SC2086
  $CXX $SANITIZER_FLAGS $DEBUG_FLAGS "$OUT/standalone_main.o" "$OUT/fuzz_$h.o" "$OUT/lsan_off.o" \
      $LIBS -o "/mayhem/fuzz_$h-standalone"
done

# Selftest (known-answer checks run by mayhem/test.sh): normal flags, no sanitizers.
# shellcheck disable=SC2086
$CC -std=gnu99 -O1 -g $COVERAGE_FLAGS $CPPFLAGS "$SRC/mayhem/harnesses/selftest.c" \
    $LIBS $COVERAGE_FLAGS -o "$OUT/swm_selftest"
