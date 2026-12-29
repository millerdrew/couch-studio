#!/usr/bin/env bash
# Runs the independent test parts side by side.
set -euo pipefail
cd "$(dirname "$0")/.."; O=build/tests; mkdir -p "$O"
F="-std=c++17 -O1 -g -Wall"; C="src/common/capture.cpp src/common/log.cpp -lpthread"
g++ $F -fsanitize=address,undefined -o "$O/t" tests/test_capture.cpp $C & a=$!
g++ $F -fsanitize=address,undefined -o "$O/m" tests/test_monitor.cpp src/common/monitor.cpp src/dsp/amp.cpp $C & b=$!
g++ $F -fsanitize=thread -o "$O/mt" tests/test_monitor.cpp src/common/monitor.cpp src/dsp/amp.cpp $C & c=$!
wait $a; wait $b; wait $c
pids=(); names=(); fail=0
go() { local n=$1; shift; names+=("$n"); "$@" > "$O/$n.log" 2>&1 & pids+=($!); }
for p in a b-new b-old; do mkdir -p "$O/$p"; go "$p" "$O/t" "$p" "$O/$p"; done
go monitor-clock "$O/m" clock
go monitor-live "$O/m" live
go amp-live "$O/m" amp
go amp-threads "$O/mt" amp           # and the amp's cab hand-over
go monitor-threads "$O/mt" live      # thread sanitizer: checks the lock-free ring
for i in "${!pids[@]}"; do
  if wait "${pids[$i]}"; then echo "${names[$i]}: PASSED"; else echo "${names[$i]}: FAILED"; tail -20 "$O/${names[$i]}.log"; fail=1; fi
done
exit $fail
