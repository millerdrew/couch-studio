#!/usr/bin/env bash
# Tests the amp engine: once with memory checks, once at full speed. Usage: tests/amp.sh [guitar.wav]
set -euo pipefail
cd "$(dirname "$0")/.."; O=build/tests; mkdir -p "$O/amp-checked" "$O/amp-fast"; G="${1:--}"
C="g++ -std=c++17 -Wall -Wno-mismatched-new-delete tests/test_amp.cpp src/dsp/amp.cpp src/dsp/ir_loader.cpp"
rm -f "$O/amp-checked.bin" "$O/amp-fast.bin"
$C -O1 -g -fsanitize=address,undefined -o "$O/amp-checked.bin" & a=$!
$C -O2 -o "$O/amp-fast.bin" & b=$!
wait $a; wait $b
"$O/amp-checked.bin" "$G" "$O/amp-checked" > "$O/amp-checked.log" 2>&1 & a=$!
"$O/amp-fast.bin" "$G" "$O/amp-fast" > "$O/amp-fast.log" 2>&1 & b=$!
fail=0
wait $a && echo "amp-checked: PASSED" || { echo "amp-checked: FAILED"; tail -8 "$O/amp-checked.log"; fail=1; }
wait $b && echo "amp-fast: PASSED" || { echo "amp-fast: FAILED"; tail -8 "$O/amp-fast.log"; fail=1; }
exit $fail
