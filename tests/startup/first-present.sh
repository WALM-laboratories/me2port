#!/bin/bash
# Regression test: the runner must reach FIRST_PRESENT and must not fault
# on a null dispatch before presenting.
#   ATTEMPTS=3 TIMEOUT=300 bash tests/startup/first-present.sh
#   RUNNER=build/startup/me2-runner ... (production runner)
#   MIN_CLEAN=2 ... (accepted bar; default is strict: all attempts clean)
# Accepted bar for the port since 2026-12-04: ATTEMPTS=3 MIN_CLEAN=2 (see INPUT.md).
set -u
cd /home/webmast/me2-port || exit 1
w=build/startup/table-provenance
ulimit -c 0
export ME1_GL=1
attempts=${ATTEMPTS:-3}
min_clean=${MIN_CLEAN:-$attempts}
runner=${RUNNER:-$w/slot-pool-runner}
pass=0
clean=0

for i in $(seq 1 "$attempts"); do
    d="$w/docs-test$i"
    mkdir -p "$d"
    "$runner" --window --game "$PWD/game" --images "$PWD/build/startup/images" \
        --docs "$d" --events-fd 3 3>"$w/test$i.events" >"$w/test$i.log" 2>&1 &
    pid=$!
    got=0
    for _ in $(seq 1 "${TIMEOUT:-240}"); do
        if grep -q FIRST_PRESENT "$w/test$i.events" 2>/dev/null; then got=1; break; fi
        kill -0 "$pid" 2>/dev/null || break
        sleep 1
    done
    kill "$pid" 2>/dev/null
    wait "$pid" 2>/dev/null

    faults=$(grep -c "Guest fault" "$w/test$i.log" 2>/dev/null || true)
    faults=${faults:-0}
    if [ "$got" = 1 ] && [ "$faults" = 0 ]; then
        echo "PASS attempt $i: FIRST_PRESENT, no guest fault"
        pass=$((pass+1)); clean=$((clean+1))
    elif [ "$got" = 1 ]; then
        echo "PARTIAL attempt $i: FIRST_PRESENT reached, but $faults fault(s) logged"
        pass=$((pass+1))
    else
        echo "FAIL attempt $i: no FIRST_PRESENT ($faults fault(s))"
    fi
done

echo "result: $pass/$attempts reached FIRST_PRESENT, $clean/$attempts clean (no guest fault); bar: $min_clean/$attempts clean"
[ "$clean" -ge "$min_clean" ]
