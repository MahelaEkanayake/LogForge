# LogForge Benchmark Methodology

## 1. Purpose

This document defines the experimental methodology for evaluating the performance and scalability of LogForge.

The objective is to measure the performance of sequential and parallel processing, understand the effect of worker count and queue capacity, evaluate the cost of per-service statistics, and compare producer-side parsing with worker-side parsing.

The experiments must be reproducible, use consistent workloads, and produce machine-readable results.

## 2. Benchmark Scope

The benchmark measures the end-to-end LogForge processing pipeline:

```text
INPUT FILE
    |
    v
FILE READER
    |
    v
LOG PARSER
    |
    v
TASK CREATION
    |
    v
BOUNDED TASK QUEUE
    |
    v
WORKER POOL
    |
    v
STATISTICS COLLECTION
    |
    v
AGGREGATION
    |
    v
PROCESSOR RESULT
```

The benchmark invokes the processor API directly.

It does not use the CLI because printing individual records introduces terminal I/O overhead that can dominate the measurement.

A minimal callback will consume records without printing, allocating memory, or performing additional processing.

### 2.1 Timing boundaries

The primary measurement begins immediately before calling:

- `log_processor_run_sequential()`,
- `log_processor_run_parallel()`, or
- `log_processor_run_parallel_batched()`; or
- `log_processor_run_parallel_batched_parsing()`.

It ends immediately after the processor function returns.

The measurement includes:

- Input file opening and reading.
- Log parsing, whether it occurs in the producer or workers.
- Raw/parsed task allocation and destruction.
- Queue operations.
- Worker creation and shutdown.
- Statistics collection.
- Statistics aggregation.

It excludes:

- Dataset generation.
- Compilation.
- CLI formatting and terminal output.
- Result destruction after the processor returns.

Result destruction must still occur after every execution. Its duration may be recorded separately as a secondary measurement.

## 3. Experimental Environment

The initial benchmark environment is:

| Component | Configuration |
|---|---|
| CPU | Intel Core i7-14650HX |
| Reported physical cores | 16 |
| Available logical CPUs | 24 |
| Architecture | x86_64 |
| Operating system | Ubuntu |
| Kernel | Linux 7.0.0-48-generic |
| Compiler | GCC 15.2.0 |
| Storage | NVMe SSD |

RAM capacity, available RAM, CPU power profile, CPU temperature, and other environmental conditions must be recorded before performance experiments.

### 3.1 Environment controls

To improve reproducibility:

1. Run benchmarks with the laptop connected to AC power.
2. Use the same operating-system power profile throughout an experiment.
3. Close unnecessary CPU-intensive applications.
4. Avoid running compilation, sanitizer tests, or other benchmarks simultaneously.
5. Allow the system to cool between experiments when thermal throttling is suspected.
6. Record the compiler flags and software revision.
7. Keep input datasets unchanged between comparable runs.

The benchmark results describe this particular hardware and software environment. They must not be treated as universal performance characteristics.

## 4. Workload Design

A deterministic synthetic dataset generator will be implemented in Python.

The generator must support:

- Configurable record count.
- Configurable number of distinct services.
- Deterministic service selection using a seed.
- Controlled severity distribution.
- Consistent timestamp and message formats.
- Output file generation outside the timed benchmark region.

All records in the initial benchmark datasets will be valid.

The initial severity distribution will be:

| Severity | Percentage |
|---|---:|
| DEBUG | 5% |
| INFO | 70% |
| WARNING | 20% |
| ERROR | 5% |

Service selection will initially use a uniform distribution.

This creates a controlled baseline. Skewed service distributions and malformed-record workloads can be introduced in later experiments.

### 4.1 Dataset sizes

| Dataset | Records |
|---|---:|
| Small | 100,000 |
| Medium | 1,000,000 |
| Large | 5,000,000 |

### 4.2 Service cardinality

| Workload | Distinct services |
|---|---:|
| Low cardinality | 16 |
| Medium cardinality | 256 |
| High cardinality | 1,024 |
| Very high cardinality | 4,096 |

The generator must use the same seed and configuration to reproduce identical datasets.

## 5. Benchmark Experiments

Each experiment changes one primary variable while keeping other workload parameters fixed.

### 5.1 Experiment A — Sequential baseline

Measure sequential processing using the 1-million-record dataset.

This establishes the baseline execution time and throughput.

### 5.2 Experiment B — Worker scaling

Compare sequential processing against parallel configurations.

| Configuration | Workers |
|---|---:|
| Parallel 1 | 1 |
| Parallel 2 | 2 |
| Parallel 3 | 4 |
| Parallel 4 | 8 |
| Parallel 5 | 12 |
| Parallel 6 | 16 |
| Parallel 7 | 24 |

Fixed parameters:

- Records: 1,000,000.
- Distinct services: 256.
- Queue capacity: 64.

The objective is to identify how processing throughput changes as worker count increases.

### 5.3 Experiment C — Queue capacity

Measure the influence of bounded queue capacity.

| Configuration | Queue capacity |
|---|---:|
| Queue 1 | 1 |
| Queue 2 | 16 |
| Queue 3 | 64 |
| Queue 4 | 256 |

Fixed parameters:

- Records: 1,000,000.
- Distinct services: 256.
- Workers: 4.

The objective is to understand the effect of queue backpressure and producer-consumer synchronization.

### 5.4 Experiment D — Service cardinality

Measure the cost of maintaining per-service statistics.

| Configuration | Distinct services |
|---|---:|
| Cardinality 1 | 16 |
| Cardinality 2 | 256 |
| Cardinality 3 | 1,024 |
| Cardinality 4 | 4,096 |

Fixed parameters:

- Records: 1,000,000.
- Workers: 4.
- Queue capacity: 64.

The objective is to evaluate the effect of hash-table growth, service lookup, worker-local statistics, and aggregation.

### 5.5 Experiment E — Dataset scaling

Evaluate how processing time changes with input size.

| Configuration | Records |
|---|---:|
| Dataset 1 | 100,000 |
| Dataset 2 | 1,000,000 |
| Dataset 3 | 5,000,000 |

Fixed parameters:

- Distinct services: 256.
- Parallel workers: 4.
- Queue capacity: 64.

Run both sequential and parallel configurations for every dataset size.

### 5.6 Experiment F — Batch-size scaling

Compare the original single-task parallel processor against the batch-enabled
parallel processor while holding the dataset, worker count, and queue capacity
constant.

| Configuration | Execution mode | Batch size |
|---|---|---:|
| Sequential baseline | sequential | N/A |
| Legacy parallel baseline | parallel | 1 task per queue operation |
| Batched 1 | batched | 1 |
| Batched 8 | batched | 8 |
| Batched 16 | batched | 16 |
| Batched 32 | batched | 32 |
| Batched 64 | batched | 64 |

Initial fixed parameters:

- Records: 1,000,000.
- Distinct services: 256.
- Workers: 4.
- Queue capacity: 64.
- Measured iterations: 5, preceded by one warm-up for every configuration.

The primary independent variable is batch size. A batch size of one uses the
batch-enabled API with one task per batch; it is not the legacy API and should
be interpreted separately. The legacy `parallel` mode remains the control for
single-task queue operations.

The experiment runner executes all configurations against the same input file
and writes the raw measurements to one CSV file. It does not randomize
configuration order; therefore, thermal or time-dependent drift should be
considered when interpreting small differences. For close results, repeat the
matrix in a different order or across multiple sessions before claiming a
meaningful improvement.

### 5.7 Experiment G — Parsing location

Compare the existing producer-parsed paths with the worker-parsed path while
holding the dataset, worker count, queue capacity, and batch size constant.

| Configuration | Mode | Parsing location | Batch size |
|---|---|---|---:|
| Sequential baseline | `sequential` | Calling thread | N/A |
| Legacy parallel | `parallel` | Single producer | Single-task queue |
| Producer-parsed batch | `batched` | Single producer | 16 |
| Worker-parsed batch | `worker-parsed` | Worker threads | 16 |

Initial fixed parameters:

- Records: 1,000,000.
- Distinct services: 256.
- Workers: 4.
- Queue capacity: 64.
- Batch size for both batch modes: 16.
- Measured iterations: 5, preceded by one warm-up per configuration.

The only intended architectural variable between the two batch configurations
is where parsing occurs. The producer still performs file reading and raw-task
creation for worker-parsed mode. This experiment therefore evaluates the
end-to-end effect of deferred parsing; it does not isolate parser CPU time from
all other producer and worker costs.

The input dataset must contain only valid records for the initial throughput
comparison so each configuration processes the same expected record count.
Malformed-record handling remains covered by correctness tests, not this
throughput matrix.

The runner writes all raw measurements to one CSV. Compare medians and
throughput, and inspect min/max or coefficient of variation before declaring a
small difference meaningful. Configuration order is fixed, so thermal and
system-load drift remain possible.

## 6. Measurement Methodology

### 6.1 Timer

Use:

```c
clock_gettime(CLOCK_MONOTONIC, &start);
```

and:

```c
clock_gettime(CLOCK_MONOTONIC, &end);
```

Elapsed time is calculated using the difference between the two timestamps.

The monotonic clock is used because wall-clock adjustments must not affect elapsed-time measurements.

### 6.2 Repetitions

Each benchmark configuration uses:

- One warm-up execution.
- Five measured executions.
- Median execution time as the primary reported result.

The minimum and maximum measured times should also be retained.

Configurations should be executed under consistent environmental conditions.

### 6.3 Cache behaviour

The initial benchmark methodology measures warm-cache performance.

Datasets are generated before benchmarking and reused across iterations. The filesystem page cache is therefore likely to contain input data during repeated executions.

These measurements must not be described as cold-storage performance.

Cold-cache and storage-specific experiments are deferred until a separate methodology is established.

### 6.4 Correctness verification

Every successful benchmark execution must verify:

- Processor status is `LOG_PROCESSOR_OK`.
- Number of processed records matches the expected record count.
- Number of accepted records matches the expected record count.
- No unexpected invalid records exist.
- Statistics aggregation succeeds.

Runs failing correctness checks must not be included in performance results.

## 7. Performance Metrics

### 7.1 Elapsed time

Total time spent inside the processor API.

Unit: seconds.

### 7.2 Record throughput

Number of successfully processed records per second.

\[
Throughput =
\frac{Records\ Processed}{Elapsed\ Time}
\]

Unit: records/second.

### 7.3 Data throughput

Input file processing bandwidth.

\[
Data\ Throughput =
\frac{File\ Size\ in\ MiB}{Elapsed\ Time}
\]

Unit: MiB/second.

### 7.4 Speedup

Compares parallel execution against the sequential baseline.

\[
Speedup =
\frac{Sequential\ Execution\ Time}
{Parallel\ Execution\ Time}
\]

### 7.5 Parallel efficiency

Measures how effectively additional workers contribute to throughput.

\[
Efficiency =
\frac{Speedup}{Worker\ Count}\times100
\]

### 7.6 Memory consumption

Peak resident memory will initially be measured using:

```bash
/usr/bin/time -v
```

The maximum resident set size will be recorded.

Memory results must be collected separately from timed throughput runs to avoid mixing external measurement overhead into elapsed-time comparisons.

## 8. Results Format

Raw measurements will be stored in CSV format.

Proposed columns:

```text
experiment
dataset_records
dataset_bytes
distinct_services
mode
worker_count
queue_capacity
batch_size
iteration
elapsed_seconds
records_per_second
mib_per_second
records_processed
status
```

Every measured execution should produce one CSV row.

A separate Python analysis script will calculate:

- Median execution time.
- Median throughput.
- Minimum and maximum execution time.
- Sequential-to-parallel speedup.
- Parallel efficiency.

Raw measurements must be preserved so that analysis can be repeated.

## 9. Benchmark Software Architecture

Benchmark tools will remain separate from production application code.

Proposed structure:

```text
benchmarks/
    generate_dataset.py
    benchmark_processor.c
    run_batch_experiments.sh
    analyze_results.py
    results/
        .gitkeep
```

The benchmark executable will link against the existing processor sources.

The `benchmark_processor` harness supports three modes:

- `sequential`: the sequential processor API.
- `parallel`: the original single-task parallel processor API.
- `batched`: the batch-enabled processor API, with an explicit batch-size argument.

For example, the original invocation remains valid:

```bash
build/benchmark_processor \
    benchmarks/data/logforge_1m_256.log \
    parallel 4 64 1000000 256 m8_5_5_parallel 5
```

A batched invocation adds the batch size as the final argument:

```bash
build/benchmark_processor \
    benchmarks/data/logforge_1m_256.log \
    batched 4 64 1000000 256 m8_5_5_batch_16 5 16
```

The `make benchmark-batch` target runs the complete fixed matrix and writes
`benchmarks/results/m8_5_5_batch_scaling.csv` by default. Make variables may
be overridden to select another dataset, worker count, repetition count, or
output path. The runner refuses to overwrite an existing result file.

The production application's entry point will remain unchanged.

Generated datasets and benchmark result CSV files will not be committed as source artifacts unless specifically selected as small, useful reference datasets.

## 10. Build and Execution

Build the benchmark harness and run the M8.5.5 batch-size matrix:

```bash
make benchmark
make benchmark-batch
```

The matrix can be configured without editing source files:

```bash
make benchmark-batch \
    BENCHMARK_INPUT=benchmarks/data/logforge_1m_256.log \
    BENCHMARK_RECORDS=1000000 \
    BENCHMARK_SERVICES=256 \
    BENCHMARK_WORKERS=4 \
    BENCHMARK_QUEUE_CAPACITY=64 \
    BENCHMARK_ITERATIONS=5 \
    BENCHMARK_BATCH_RESULTS=benchmarks/results/m8_5_5_batch_scaling.csv
```

The output file must not already exist. Move or remove an earlier result before
repeating the run, or choose a new output path.

Performance builds must not use AddressSanitizer, UndefinedBehaviorSanitizer, or ThreadSanitizer.

Those tools introduce substantial runtime overhead and are intended for correctness and reliability analysis rather than performance measurement.

The benchmark executable will use the normal optimized build configuration.

## 11. Interpretation

The experiments will distinguish three different performance questions:

**End-to-end pipeline performance:** How quickly can LogForge read, parse, process, and aggregate a complete input file?

**CPU processing performance:** How much computation can the processor perform independently of filesystem and producer-consumer overhead?

**Storage performance:** How quickly can the underlying storage deliver input data?

The initial M8 experiments address end-to-end pipeline performance under warm-cache conditions.

CPU-specific and cold-storage investigations are separate experiments and must not be inferred from the initial results.

## 12. Completion Criteria

M8.1 is complete when:

1. The experimental variables and fixed parameters are documented.
2. Timing boundaries are explicitly defined.
3. Dataset generation requirements are established.
4. Performance metrics and equations are documented.
5. Repetition and correctness-verification policies are documented.
6. The benchmark architecture and results format are defined.

M8.2 begins with implementation of the deterministic synthetic dataset generator.
## 13. M8.5.5 Benchmark Harness Status

M8.5.5 adds the `batched` execution mode to `benchmark_processor.c`, a CSV
`batch_size` column, and `run_batch_experiments.sh` for the fixed sequential,
legacy parallel, and batch-size matrix. The `make benchmark-batch` target
builds the executable and runs that matrix. The harness checks every warm-up
and measured run before retaining its timing. The test procedure is documented
in `docs/testing/benchmark_test_plan.md`.

M8.5.5 completion means the measurement tooling is ready and smoke-tested. It
does not mean batching has demonstrated a speedup. Performance conclusions
must be drawn from the raw results collected on the target machine under the
documented experimental conditions.
