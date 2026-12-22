#!/usr/bin/env sh

set -eu

usage() {
    cat >&2 <<'USAGE'
Usage:
  run_batch_experiments.sh <benchmark_binary> <input> <records> <services> \
      <workers> <queue_capacity> <iterations> <output_csv>

Runs sequential, legacy single-task parallel, and batch-enabled parallel
configurations with batch sizes 1, 8, 16, 32, and 64.
The queue capacity must be at least 64.
The output file must not already exist.
USAGE
}

if [ "$#" -ne 8 ]; then
    usage
    exit 2
fi

benchmark_bin=$1
input=$2
records=$3
services=$4
workers=$5
queue_capacity=$6
iterations=$7
output_csv=$8

for numeric_value in "$records" "$services" "$workers" "$queue_capacity" "$iterations"; do
    case "$numeric_value" in
        ''|*[!0-9]*)
            echo "Error: numeric parameters must be non-negative integers." >&2
            exit 2
            ;;
    esac
done

if [ "$records" -eq 0 ] || [ "$services" -eq 0 ] ||
   [ "$services" -gt "$records" ] || [ "$workers" -eq 0 ] ||
   [ "$queue_capacity" -lt 64 ] || [ "$iterations" -eq 0 ]; then
    echo "Error: invalid counts; workers must be positive and queue_capacity must be at least 64." >&2
    exit 2
fi

if [ ! -x "$benchmark_bin" ]; then
    echo "Error: benchmark executable '$benchmark_bin' is missing or not executable." >&2
    exit 1
fi

if [ ! -f "$input" ]; then
    echo "Error: input dataset '$input' does not exist." >&2
    exit 1
fi

if [ -e "$output_csv" ]; then
    echo "Error: output '$output_csv' already exists; move or remove it before rerunning." >&2
    exit 1
fi

output_dir=$(dirname "$output_csv")
mkdir -p "$output_dir"
tmp_dir=$(mktemp -d)
trap 'rm -rf "$tmp_dir"' EXIT HUP INT TERM
combined_csv="$tmp_dir/combined.csv"
run_csv="$tmp_dir/run.csv"

input_base=$(basename "$input")
input_base=${input_base%.*}
experiment_prefix=$(printf '%s' "$input_base" | tr -c 'A-Za-z0-9_.-' '_')

append_run() {
    mode=$1
    experiment=$2
    batch_size=${3-}

    if [ "$mode" = "sequential" ]; then
        "$benchmark_bin" "$input" sequential 1 0 \
            "$records" "$services" "$experiment" "$iterations" \
            > "$run_csv"
    elif [ -n "$batch_size" ]; then
        "$benchmark_bin" "$input" "$mode" "$workers" "$queue_capacity" \
            "$records" "$services" "$experiment" "$iterations" "$batch_size" \
            > "$run_csv"
    else
        "$benchmark_bin" "$input" "$mode" "$workers" "$queue_capacity" \
            "$records" "$services" "$experiment" "$iterations" \
            > "$run_csv"
    fi

    if [ ! -f "$combined_csv" ]; then
        cp "$run_csv" "$combined_csv"
    else
        tail -n +2 "$run_csv" >> "$combined_csv"
    fi
}

printf 'Running sequential baseline...\n' >&2
append_run sequential "m855_${experiment_prefix}_sequential"

printf 'Running legacy single-task parallel baseline...\n' >&2
append_run parallel "m855_${experiment_prefix}_parallel"

for batch_size in 1 8 16 32 64; do
    printf 'Running batched parallel (batch_size=%s)...\n' "$batch_size" >&2
    append_run batched "m855_${experiment_prefix}_batch_${batch_size}" "$batch_size"
done

mv "$combined_csv" "$output_csv"
printf '\nBenchmark matrix completed. Raw results: %s\n' "$output_csv" >&2
