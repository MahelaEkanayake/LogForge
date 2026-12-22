# LogForge

**LogForge** is a C-based log analytics engine under development. It is being built as a practical systems-programming project covering C, Linux/POSIX APIs, memory ownership, file I/O, concurrency, testing, debugging, and performance engineering.

> **Project status:** M1–M5.5 and M6.1–M6.4 are implemented and tested. M6 includes checked worker statistics, per-service aggregation, high-cardinality validation, and top error-prone service ranking in the CLI. Sanitizer and concurrency regression coverage is maintained throughout development.

## Project goals

- Read and process large log files.
- Parse log records into structured fields.
- Classify records by severity and service.
- Calculate aggregate log statistics.
- Rank services by their ERROR-record counts.
- Support sequential and multithreaded processing.
- Use a bounded producer-consumer queue and a configurable worker pool.
- Measure throughput, execution time, memory use, and worker scalability.
- Keep the implementation testable, documented, and reproducible.

## Log record format

The initial record format is:

```text
timestamp|severity|service|message
```

Example:

```text
2026-12-17 17:20:00|ERROR|storage|Disk almost full
```

The parser accepts the uppercase severity values `DEBUG`, `INFO`, `WARNING`, and `ERROR`. Field validation and parser limitations are described in [the log format specification](docs/design/log_format.md).

## Command-line usage

Build the application:

```bash
make
```

Run sequential processing (the default):

```bash
./build/logforge --input data/sample.log
```

Run parallel processing with four workers and a bounded queue of 64 tasks:

```bash
./build/logforge \
    --input data/sample.log \
    --mode parallel \
    --workers 4 \
    --queue-capacity 64
```

Use `./build/logforge --help` to display all options. The input path is
required. Supported modes are `sequential` and `parallel`; sequential mode is
the default. Worker and queue options are accepted only with parallel mode.
Malformed records are skipped and counted. A successful run prints each
parsed record followed by a summary of lines read, accepted records, completed
records, invalid records, the number of distinct services, and each service's
record/severity totals. It then displays up to five services ranked by ERROR
count, with alphabetical service-name ordering for ties. Parallel record output
is not guaranteed to follow input order. See [the CLI design](docs/design/cli.md) for the full interface
and exit-status contract.

The repository includes an eight-record example at `data/sample.log`. Batch-enabled processor regression coverage is included in `make test`, `make test-sanitize`, and `make test-tsan`; see `docs/testing/batched_processor_test_plan.md`. High-cardinality sequential and parallel statistics validation is available with `make test-cardinality`; see the [M6.3.6 test plan](docs/testing/high_cardinality_test_plan.md).

## Technology

- C11 and GCC (or another compatible compiler)
- Linux and POSIX APIs
- POSIX `getline()` for dynamic line reading
- POSIX threads (`pthreads`), mutexes, and condition variables
- GNU Make
- AddressSanitizer, UndefinedBehaviorSanitizer, and ThreadSanitizer

## Repository layout

```text
LogForge/
├── include/       # Public interfaces and shared types
├── src/           # Application and component implementations
├── tests/         # Unit, concurrency, processor, and CLI integration tests
├── experiments/   # Standalone learning exercises
├── data/          # Sample log input
├── docs/          # Design, decisions, and testing documentation
├── benchmarks/    # Future benchmark tools and recorded results
└── Makefile       # Application build and test workflows
```

Experiments are kept separate from production application code. The `src/main.c` application entry point accepts an input file and processing options, invokes the M5 processing engine, prints parsed records, and reports processing totals.

## Implemented milestones

### M1 — Reusable log parsing and task ownership

M1 provides:

- `log_record_t`: parsed timestamp, severity, service, and message fields.
- `parse_log_level()`: maps a supported severity string to `log_level_t`.
- `parse_log_line()`: splits a mutable input line in place and populates a `log_record_t`.
- `log_task_t`: owns an independent copy of the input line and contains the parsed record.
- `create_log_task()` / `destroy_log_task()`: create and release task-owned memory.

### M2 — File reader and dynamic input handling

M2 provides:

- An opaque `log_reader_t` that owns a `FILE *`, a reusable `getline()` buffer, and a consumed-line counter.
- `log_reader_open()`, `log_reader_next()`, `log_reader_line_number()`, and `log_reader_close()`.
- LF and CRLF line-ending removal, embedded-null rejection, long-line support, and handling of a final line without a newline.
- Recovery after a malformed/rejected line so the caller can request the next record.
- Independent `log_task_t` objects created from the reader's reusable buffer.
- Explicit output-pointer and ownership contracts.

A single reader instance is intended for one reading thread. The caller owns and must destroy every task returned successfully by `log_reader_next()`; closing the reader does not destroy those tasks.

### M3 — Bounded producer-consumer task queue

M3 provides a standalone bounded FIFO queue of `log_task_t *` values:

- Circular-buffer storage with fixed capacity and O(1) push/pop index updates.
- A mutex protecting queue state and task-pointer slots.
- `not_empty` and `not_full` condition variables for blocking producer/consumer operations.
- Nonblocking `task_queue_try_push()` / `task_queue_try_pop()` and blocking `task_queue_push()` / `task_queue_pop()`.
- `task_queue_close()` for permanent closure, waking all waiters and allowing consumers to drain already queued tasks.
- Explicit ownership transfer: successful push transfers a task to the queue; successful pop transfers it to the consumer.
- Queue destruction that releases tasks still owned by the queue, after all threads using it have terminated.

The queue is tested as an independent component and is used internally by the M4 worker pool. The application uses the queue indirectly through the worker pool and M5 processing engine rather than calling the queue API directly. M8.5.8.6 adds optional worker-pool task-release callbacks so pooled task objects can be recycled without changing the legacy destruction path.

### M4 — POSIX worker thread pool

M4 provides a fixed-size worker pool built on the M3 bounded queue:

- An opaque `worker_pool_t` interface with create, start, submit, shutdown, and destroy operations.
- A configurable worker count and bounded queue capacity.
- Stable per-worker argument records and worker IDs in the range `[0, worker_count)`.
- Blocking task submission when the queue is full, with queue closure waking blocked submitters.
- Explicit task ownership: successful submission transfers ownership to the pool; legacy workers destroy tasks after processing, while release-enabled workers transfer completed batches through a caller-supplied release callback.
- Graceful shutdown that closes the queue, drains accepted tasks, and joins created workers.
- Startup rollback when `pthread_create()` fails, including cleanup after partial worker creation.
- A shared callback context whose lifetime and synchronization remain the caller's responsibility.

The processing callback borrows the task pointer and must not free or retain it after returning. Optional release-enabled constructors accept an all-or-nothing batch-release callback for reusable task pools; failed releases remain owned by the worker pool and are retried during shutdown. Both callbacks may run concurrently and must synchronize shared context data. Callbacks must not shut down their own pool or submit recursively to the same bounded pool. Pool lifecycle operations (`start`, `shutdown`, and `destroy`) must be externally serialized. Before destruction, the application must ensure that all outstanding submissions have returned and all custom releases have succeeded.

### M5 — Sequential and parallel processing engine with CLI

M5 provides `log_processor_run_sequential()` and `log_processor_run_parallel()`. Both modes consume records through the M2 reader and invoke a caller-supplied callback. Parallel mode uses the M4 worker pool and its bounded queue, including backpressure and graceful draining of accepted tasks. M8.5.4 adds `log_processor_run_parallel_batched()` as a separate batch-enabled execution path; it collects producer tasks and submits queue batches while the original single-task API remains available. The processor reports lines read, accepted records, completed callbacks, malformed records, aggregate severity totals, and aggregate per-service totals. `log_processor_result_t` owns its service table and must be released with `log_processor_result_destroy()`. Its callback context must remain valid until the processing call returns; cleanup retries a failed worker-pool shutdown a bounded number of times and fails fast if safe worker termination cannot be established. M5.4 includes deterministic tests for reader I/O errors, submission ownership, worker failures, allocation failures across processor initialization, accepted-task draining, and error precedence when producer and worker failures overlap. M5.5 connects the processor to the application CLI.

### M6 — Per-worker statistics, service aggregation, and error ranking (completed)

M6.1 provides checked statistics primitives. M6.2 integrates worker-local severity counting and post-shutdown aggregation. M6.3 adds a service hash table to each worker's statistics, records service and severity counts transactionally, aggregates service tables after all workers terminate, and transfers the aggregate into caller-owned processing results. M6.3.6 validates 4,096 distinct services in sequential and parallel processing. M6.4 adds `log_service_table_rank_errors()`, which ranks services by descending ERROR count with alphabetical tie-breaking, excludes zero-error services, and returns a caller-owned array of borrowed service pointers. The CLI displays the top five after processing completes. Ranking is post-processing and adds no shared state or locking to the record-processing path.

## Build and test

Run these commands from the repository root.

Build the application and run the sample log sequentially:

```bash
make clean
make
./build/logforge --input data/sample.log
```

Run the parser, task, reader, queue, worker-pool, log-processor, and CLI integration test suites:

```bash
make test
```

Run only the CLI integration tests:

```bash
make test-cli
```

Run only the statistics unit tests:

```bash
make test-stats
```

Run all suites with AddressSanitizer, UndefinedBehaviorSanitizer, and leak detection:

```bash
make test-sanitize
```

Run the concurrent queue, worker-pool, and log-processor suites with ThreadSanitizer:

```bash
make test-tsan
```

Build products and test executables are placed under `build/`, which is ignored by Git. The advanced worker-pool tests use GNU linker wrapping (`-Wl,--wrap`) to inject `pthread_create()` failures and observe the blocked-producer condition wait. The log-processor tests use linker wrapping to inject a one-shot `pthread_join()` failure and verify shutdown retry behavior. Those targets are intended for the GCC/GNU ld Linux toolchain. Sanitizer targets require a compiler/runtime with the corresponding sanitizer support.

## Documentation

- [Documentation index](docs/README.md)
- [Log format specification](docs/design/log_format.md)
- [Log parser design](docs/design/log_parser.md)
- [Log task and memory ownership](docs/design/log_task_ownership.md)
- [Log reader design](docs/design/log_reader.md)
- [Bounded task queue design](docs/design/task_queue.md)
- [Worker pool design](docs/design/worker_pool.md)
- [Worker pool custom task release design](docs/design/worker_pool_release.md)
- [Log processor design](docs/design/log_processor.md)
- [Per-worker statistics design](docs/design/log_stats.md)
- [Service error ranking design — M6.4](docs/design/service_ranking.md)
- [Command-line interface design](docs/design/cli.md)
- [M1 test plan](docs/testing/m1_test_plan.md)
- [M2 test plan](docs/testing/m2_test_plan.md)
- [M3 task queue test plan](docs/testing/task_queue_test_plan.md)
- [M4/M8.5.8.6 worker-pool test plan](docs/testing/worker_pool_test_plan.md)
- [M5 log processor test plan](docs/testing/log_processor_test_plan.md)
- [CLI integration test plan](docs/testing/cli_test_plan.md)
- [Service error ranking test plan — M6.4](docs/testing/service_ranking_test_plan.md)
- [ADR-001: In-place parsing](docs/decisions/ADR-001-in-place-parsing.md)
- [ADR-002: Task-owned input buffer](docs/decisions/ADR-002-task-owned-input-buffer.md)
- [ADR-003: Dynamic file reader](docs/decisions/ADR-003-dynamic-file-reader.md)
- [ADR-004: Blocking synchronized task queue](docs/decisions/ADR-004-blocking-task-queue.md)
- [ADR-005: POSIX worker pool built on the bounded task queue](docs/decisions/ADR-005-worker-pool.md)

## Development roadmap

| Milestone | Scope | Status |
|---|---|---|
| M1 | Log records, parser, task creation, and ownership | Completed |
| M2 | File reader and dynamic input handling | Completed |
| M3 | Bounded queue, mutex, condition variables, close and drain | Completed and tested |
| M4 | Configurable POSIX worker thread pool and lifecycle | Completed and tested |
| M5 | Sequential and parallel processing engine, ownership, error-path regression, and CLI | Completed and tested |
| M6 | Per-worker severity and per-service statistics, aggregation, high-cardinality validation, and top error-prone service ranking | Completed (M6.1–M6.4) |
| M7 | Debugging, reliability, and sanitizer coverage | Continuous throughout |
| M8 | Benchmarking, batch optimization, worker-side parsing, and memory allocation optimization | In progress (M8.1–M8.5.8.5) |
| M9 | Release workflow and complete engineering documentation | Planned |

## Engineering workflow

Each milestone follows this cycle:

1. Learn the relevant C/Linux/systems concepts.
2. Design the component and document its interface and ownership rules.
3. Implement the component.
4. Test normal cases, error cases, and relevant memory/concurrency properties.
5. Update the engineering documentation.
6. Review the complete change set.
7. Commit the tested milestone with a descriptive Git message.

Documentation describes the implementation that exists today. The bounded queue, worker pool, sequential/single-task parallel processor, batch-enabled parallel processor, command-line application, per-worker severity aggregation, per-service aggregation, result ownership, CLI service summaries, the M6.3.6 high-cardinality regression, and M6.4 top error-prone service ranking are implemented and tested. JSON output remains future work. M8.5.5 and M8.5.6 establish batch-size and worker-scaling baselines. M8.5.7.1 adds raw tasks and deferred parsing, and M8.5.7.2 adds worker-side parsing while preserving existing processor APIs. M8.5.7.3 adds a benchmark comparison between producer-side and worker-side parsing. M8.5.8.2 combines task metadata and its copied input in one allocation. M8.5.8.5 adds a bounded reusable task pool with retained per-slot input buffers. M8.5.8.6 adds custom worker-pool batch-release callbacks, shutdown retries and queued-task recovery for pooled ownership. M8.5.8.7 integrates the task pool into a new worker-parsed processor API while preserving existing processor entry points. The pooled path passes normal, ASan/UBSan and ThreadSanitizer verification; a separate benchmark comparison is still required before claiming a performance improvement.


### Reusable task-pool processing

The parallel worker-parsed processor also exposes
`log_processor_run_parallel_batched_parsing_with_task_pool()`. This mode
reads lines into the reader's borrowed buffer, copies them into reusable task
slots, parses them on worker threads, and returns completed task batches to
the pool. The existing sequential, parallel, batched, and worker-parsed APIs
retain their existing allocation and ownership behaviour.
