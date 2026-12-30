#!/usr/bin/env bash
# Tests the recorder: engine and buttons, with memory checks and with thread checks, side by side.
set -euo pipefail
cd "$(dirname "$0")/.."; O=build/tests; mkdir -p "$O"
# macOS has no timeout(1): perl's alarm does the same job.
command -v timeout >/dev/null || timeout() { perl -e 'alarm shift; exec @ARGV' "$@"; }
C="g++ -std=c++17 -O1 -g -Wall tests/test_recorder.cpp src/recorder/session.cpp src/recorder/takes.cpp src/recorder/waves.cpp src/phase4/app.cpp src/dsp/amp.cpp src/dsp/ir_loader.cpp src/common/monitor.cpp src/common/capture.cpp src/common/log.cpp -lpthread"
$C -fsanitize=address,undefined -o "$O/rec-memory" & a=$!
$C -fsanitize=thread -o "$O/rec-threads" & b=$!
wait $a; wait $b
pids=(); names=(); fail=0
for m in memory threads; do for p in engine app; do
  n="rec-$m-$p"; rm -rf "${O:?}/$n.d"; mkdir -p "$O/$n.d"; names+=("$n")
  timeout 85 "$O/rec-$m" "$p" "$O/$n.d" > "$O/$n.log" 2>&1 & pids+=($!)
done; done
for i in "${!pids[@]}"; do n=${names[$i]}
  if wait "${pids[$i]}" && ! grep -q "WARNING: ThreadSanitizer" "$O/$n.log"; then echo "$n: PASSED"; else echo "$n: FAILED"; grep -v "^\[couch" "$O/$n.log" | tail -25; fail=1; fi
done
exit $fail
