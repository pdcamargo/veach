#!/bin/sh
# Runs a benchmark alone: waits (at most 30 min) for the 1-minute load average to fall under VEACH_BENCH_MAX_LOAD
# (default 4), then takes the machine-wide benchmark lock (one benchmark at a time, across worktrees and agents) only
# for the run itself, and prints the load before and after so a reader can judge the numbers.
#   tools/scripts/bench.sh build/release/tests/veach-bench-physics --bodies 2000
lock=/tmp/veach-bench.lock
max_load=${VEACH_BENCH_MAX_LOAD:-4}
load() { sysctl -n vm.loadavg | awk '{print $2}'; }
waited=0
while [ "$(load | awk -v m="$max_load" '{print ($1 > m)}')" = 1 ] && [ "$waited" -lt 1800 ]; do
    sleep 10
    waited=$((waited + 10))
done
until mkdir "$lock" 2>/dev/null; do
    if [ -f "$lock/pid" ] && ! kill -0 "$(cat "$lock/pid")" 2>/dev/null; then
        rm -rf "$lock"  # the holder died
        continue
    fi
    sleep 5
done
echo $$ > "$lock/pid"
trap 'rm -rf "$lock"' EXIT INT TERM
echo "bench: load before $(load) (limit $max_load, waited ${waited}s)"
"$@"
status=$?
echo "bench: load after $(load)"
exit $status
