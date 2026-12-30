#!/bin/sh
#runs normal design + 7 others that each change 1 thing
set -e
OUT=Data/Output/portfolio/design
BIN=./build/BackTester
PAIRS=Data/Input/stooq/pairs.csv
mkdir -p $OUT

run() { #Name then what's different
    name="$1"; shift
    $BIN walkforward $PAIRS --arms K,S --end 2015-12-31 --last-year 2015 --out "$OUT/$name" --quiet "$@" > /dev/null
}
#Only run this 1
if [ -n "$1" ]; then
    run "$@"
else
    run h0
    run c1_stop_6            --stop-z 6
    run c2_entry_2.5         --entry-z 2.5
    run c3_trace_1.25x       --select-margin 1.25
    run c4_kalman_q_1e-7     --kalman-q 1e-7
    run c5_z_window_120      --z-window 120
    run c6_windows_6_months  --window-months 6
    run c7_equal_notional    --sizing gross
fi
.venv/bin/python -I tools/design_table.py $OUT
