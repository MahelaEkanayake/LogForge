# Benchmark Harness, Batch Matrix, and Worker-Parsing Test Plan — M8.5.5/M8.5.7.3

## 1. Purpose

Verify that the benchmark executable can invoke the sequential, legacy
single-task parallel, producer-parsed batch, and worker-parsed batch processor
APIs; validates results before reporting timings; and writes a consistent CSV
schema.

Performance assertions are intentionally excluded from this test plan. A
correct benchmark harness must not assume that a particular configuration is
faster.

## 2. Build and CLI checks

Build the optimized benchmark executable with the repository's strict compiler
warnings:

```bash
make clean
make benchmark
```

Check the usage text:

```bash
build/benchmark_processor --help
```

The original sequential and parallel command forms must remain accepted. The
batched mode must require an explicit batch-size argument.

## 3. Mode checks

Use a deterministic dataset whose record and service counts are known. Invoke:

- `sequential` with one worker and queue capacity zero.
- `parallel` with positive worker count and queue capacity.
- `batched` with batch sizes 1, 8, 16, 32, and 64, where the queue capacity is
  at least the selected batch size.
- `worker-parsed` with an explicit batch size no greater than queue capacity.

Every warm-up and measured iteration must return `OK`, and the harness must
reject an execution if lines read, records accepted, records processed, or
invalid-record count does not match the expected workload.

## 4. Argument-validation checks

The harness must reject:

- Unknown execution modes.
- Sequential mode with worker count other than one or a nonzero queue capacity.
- Parallel or batched mode with zero workers or zero queue capacity.
- Batched mode without an explicit batch size.
- Batch size zero or greater than queue capacity.
- A batch-size argument supplied to sequential or legacy parallel mode.
- Invalid numeric values, experiment labels, or dataset metadata.

## 5. CSV checks

Every successful measured iteration must produce exactly one row with these
14 columns:

```text
experiment,dataset_records,dataset_bytes,distinct_services,mode,
worker_count,queue_capacity,batch_size,iteration,elapsed_seconds,
records_per_second,mib_per_second,records_processed,status
```

The sequential mode records batch size zero; legacy single-task parallel
records batch size one; batch-enabled parallel records the configured batch
size. Every row must report `status=OK` and the expected processed-record
count.

## 6. Experiment-runner checks

Run the matrix against a small deterministic dataset first:

```bash
make benchmark-batch \
    BENCHMARK_INPUT=benchmarks/data/logforge_100k_16.log \
    BENCHMARK_RECORDS=100000 \
    BENCHMARK_SERVICES=16 \
    BENCHMARK_WORKERS=4 \
    BENCHMARK_QUEUE_CAPACITY=64 \
    BENCHMARK_ITERATIONS=2 \
    BENCHMARK_BATCH_RESULTS=/tmp/logforge_batch_smoke.csv
```

For two measured iterations, the output must contain 14 data rows plus one
header row: one sequential configuration, one legacy parallel configuration,
and five batch-enabled configurations.

The runner must refuse to overwrite an existing output file. On any failed
configuration, it must not publish a partial result file at the requested
output path.

## 7. Full experiment

After the smoke checks, run the default one-million-record matrix using the
same fixed dataset, worker count, and queue capacity for all parallel modes.
Preserve the raw CSV. Interpret differences using medians and consider
repeating the matrix if results are close or environmental conditions change.


## 8. Worker-side parsing mode — M8.5.7.3

The benchmark harness must accept `worker-parsed` and invoke
`log_processor_run_parallel_batched_parsing()`. It uses the same callback,
record validation, timer boundaries, and CSV schema as the other modes.

Check the mode directly on the 100,000-record dataset:

```bash
build/benchmark_processor \
    benchmarks/data/logforge_100k_16.log worker-parsed 4 64 \
    100000 16 m8573_worker_parsed_smoke 2 16
```

The run must produce one warm-up and two measured iterations. Both rows must
report `mode=worker-parsed`, `batch_size=16`, `records_processed=100000`, and
`status=OK`.

Run the four-mode experiment matrix:

```bash
make benchmark-parsing \
    BENCHMARK_INPUT=benchmarks/data/logforge_100k_16.log \
    BENCHMARK_RECORDS=100000 \
    BENCHMARK_SERVICES=16 \
    BENCHMARK_WORKERS=4 \
    BENCHMARK_QUEUE_CAPACITY=64 \
    BENCHMARK_ITERATIONS=2 \
    BENCHMARK_PARSING_RESULTS=/tmp/logforge_parsing_smoke.csv
```

For two measured iterations, the CSV must contain eight data rows plus one
header: one sequential, one legacy parallel, one producer-parsed batched, and
one worker-parsed batched configuration. The runner must not overwrite an
existing result and must not publish partial output if any configuration
fails.

For the full experiment, use the default one-million-record dataset and five
measured iterations. No expected speedup is part of the correctness criteria.
