#!/usr/bin/env sh

set -eu

usage() {
    cat >&2 <<'USAGE'
Usage:
  run_parallel_parsing_experiments.sh <benchmark_binary> <input> <records> \
      <services> <workers> <queue_capacity> <iterations> <output_csv>

Compares four processor paths on the same input:
  1. sequential (producer/main thread parses)
  2. legacy parallel (producer/main thread parses; single-task queue)
  3. batched parallel (producer parses; batch size 16)
  4. worker-parsed parallel (workers parse; batch size 16)

The queue capacity must be at least 16. The output file must not already exist.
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
   [ "$queue_capacity" -lt 16 ] || [ "$iterations" -eq 0 ]; then
    echo "Error: invalid counts; workers must be positive and queue_capacity at least 16." >&2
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
        "$benchmark_bin" "$input" parallel "$workers" "$queue_capacity" \
            "$records" "$services" "$experiment" "$iterations" \
            > "$run_csv"
    fi

    if [ ! -f "$combined_csv" ]; then
        cp "$run_csv" "$combined_csv"
    else
        tail -n +2 "$run_csv" >> "$combined_csv"
    fi
}

printf 'Running sequential baseline (producer parses)...\n' >&2
append_run sequential "m8573_${experiment_prefix}_sequential"

printf 'Running legacy parallel baseline (producer parses)...\n' >&2
append_run parallel "m8573_${experiment_prefix}_legacy_parallel"

printf 'Running batched parallel (producer parses, batch_size=16)...\n' >&2
append_run batched "m8573_${experiment_prefix}_producer_parsed_batch16" 16

printf 'Running batched parallel (workers parse, batch_size=16)...\n' >&2
append_run worker-parsed "m8573_${experiment_prefix}_worker_parsed_batch16" 16

mv "$combined_csv" "$output_csv"
printf '\nParallel-parsing benchmark completed. Raw results: %s\n' "$output_csv" >&2
