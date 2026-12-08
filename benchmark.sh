#!/usr/bin/env bash

invocation_dir=$PWD
script_dir=$(cd "$(dirname "$0")" && pwd)
cd "$script_dir"
set -euo pipefail

if [[ $# -lt 1 || $# -gt 2 ]]; then
    echo "Usage: $0 <source.mrs> [iterations]" >&2
    exit 1
fi

input=$1
if [[ "$input" != /* ]]; then
    input="$invocation_dir/$input"
fi
if [[ ! -f "$input" ]]; then
    echo "Input file not found: $input" >&2
    exit 1
fi

iterations=${2:-3}
if [[ ! $iterations =~ ^[1-9][0-9]*$ ]]; then
    echo "Iterations must be a positive integer" >&2
    exit 1
fi
if [[ ! -x /usr/bin/time ]]; then
    echo "GNU time is required at /usr/bin/time" >&2
    exit 1
fi

work_dir=$(mktemp -d "${TMPDIR:-/tmp}/minirust-benchmark.XXXXXX")
trap 'rm -rf -- "$work_dir"' EXIT

BIN_DIR="$work_dir/bin" ./compile.sh

run_benchmarks() {
    local mode=$1
    local option=$2
    local compile_times="$work_dir/$mode.compile-times"
    local execution_times="$work_dir/$mode.execution-times"
    local run_dir
    local iteration

    : > "$compile_times"
    : > "$execution_times"
    for ((iteration = 1; iteration <= iterations; iteration++)); do
        run_dir="$work_dir/$mode/run-$iteration"
        mkdir -p "$run_dir"
        if [[ -n $option ]]; then
            if ! /usr/bin/time -f '%e' -o "$compile_times" -a \
                env BIN_DIR="$work_dir/bin" ./run.sh "$input" "$run_dir" "$option" \
                > "$work_dir/$mode.compile-output" 2> "$work_dir/$mode.compile-error"; then
                cat "$work_dir/$mode.compile-error" >&2
                return 1
            fi
        else
            if ! /usr/bin/time -f '%e' -o "$compile_times" -a \
                env BIN_DIR="$work_dir/bin" ./run.sh "$input" "$run_dir" \
                > "$work_dir/$mode.compile-output" 2> "$work_dir/$mode.compile-error"; then
                cat "$work_dir/$mode.compile-error" >&2
                return 1
            fi
        fi
        if ! /usr/bin/time -f '%e' -o "$execution_times" -a \
            java -cp "$run_dir" Main \
            > "$work_dir/$mode.program-output" 2> "$work_dir/$mode.execution-error"; then
            cat "$work_dir/$mode.execution-error" >&2
            return 1
        fi
    done
}

run_benchmarks optimized ""
run_benchmarks unoptimized "--no-opt"
if ! cmp -s "$work_dir/optimized.program-output" "$work_dir/unoptimized.program-output"; then
    echo "Optimized and unoptimized program outputs differ" >&2
    diff -u "$work_dir/optimized.program-output" "$work_dir/unoptimized.program-output" >&2 || true
    exit 1
fi

average() {
    awk '{ total += $1 } END { if (NR) printf "%.6f", total / NR; else printf "n/a" }' "$1"
}

printf 'Average over %s run(s), seconds (compiler build excluded)\n' "$iterations"
printf '%-14s %16s %16s\n' "Mode" "Compile time" "Execution time"
printf '%-14s %16s %16s\n' "Optimized" \
    "$(average "$work_dir/optimized.compile-times")" \
    "$(average "$work_dir/optimized.execution-times")"
printf '%-14s %16s %16s\n' "Unoptimized" \
    "$(average "$work_dir/unoptimized.compile-times")" \
    "$(average "$work_dir/unoptimized.execution-times")"
