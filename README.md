# LogForge

**LogForge** is a C-based log analytics engine under development. It is being built as a practical systems-programming project covering C, Linux/POSIX APIs, memory ownership, file I/O, concurrency, testing, debugging, and performance engineering.

> **Project status:** M1 (log parsing and task ownership) and M2 (dynamic file reading) are implemented. Their unit-test suites pass through the unified Makefile workflow, including AddressSanitizer, UndefinedBehaviorSanitizer, and leak detection. The reusable reader is not yet wired into `src/main.c`; the executable remains a development placeholder. The bounded queue, worker pool, and end-to-end analytics are future milestones.

## Project goals

- Read and process large log files.
- Parse log records into structured fields.
- Classify records by severity and service.
- Calculate aggregate log statistics.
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

The repository includes an eight-record example at `data/sample.log`.

## Technology

- C11 and GCC (or another compatible compiler)
- Linux and POSIX APIs
- POSIX `getline()` for dynamic line reading
- POSIX threads (`pthreads`) for the planned queue and worker pool
- GNU Make
- AddressSanitizer and UndefinedBehaviorSanitizer for memory/undefined-behaviour checks

## Repository layout

```text
LogForge/
├── include/       # Public interfaces and shared types
├── src/           # Application implementation
├── tests/         # Unit and integration tests
├── experiments/   # Standalone learning exercises
├── data/          # Sample log input
├── docs/          # Design, decisions, and testing documentation
├── benchmarks/    # Future benchmark tools and recorded results
└── Makefile       # Application build and test workflows
```

Experiments are kept separate from production application code. The current `src/main.c` only prints a development-environment initialization message; building `build/logforge` does not yet run log analytics.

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
- LF and CRLF line-ending removal, embedded-null rejection, and support for long lines and a final line without a newline.
- Recovery after a malformed/rejected line so the caller can request the next record.
- Independent `log_task_t` objects created from the reader's reusable buffer.
- Explicit output-pointer and ownership contracts.

A single reader instance is intended for use by one reading thread. The caller owns and must destroy every task returned successfully by `log_reader_next()`; closing the reader does not destroy those tasks.

## Build and test

Run these commands from the repository root.

Build the application placeholder:

```bash
make clean
make
./build/logforge
```

Run all parser, task, and reader tests:

```bash
make test
```

Run all three test suites with AddressSanitizer, UndefinedBehaviorSanitizer, and leak detection:

```bash
make test-sanitize
```

Test executables and application build products are placed under `build/`, which is ignored by Git. The sanitizer target requires a compiler/runtime with AddressSanitizer and UndefinedBehaviorSanitizer support.

## Documentation

- [Documentation index](docs/README.md)
- [Log format specification](docs/design/log_format.md)
- [Log parser design](docs/design/log_parser.md)
- [Log task and memory ownership](docs/design/log_task_ownership.md)
- [Log reader design](docs/design/log_reader.md)
- [Task queue design (M3.2 sequential implementation)](docs/design/task_queue.md)
- [M1 test plan](docs/testing/m1_test_plan.md)
- [M2 test plan](docs/testing/m2_test_plan.md)
- [M3.2 task queue test plan](docs/testing/task_queue_test_plan.md)
- [ADR-001: In-place parsing](docs/decisions/ADR-001-in-place-parsing.md)
- [ADR-002: Task-owned input buffer](docs/decisions/ADR-002-task-owned-input-buffer.md)
- [ADR-003: Dynamic file reader](docs/decisions/ADR-003-dynamic-file-reader.md)

## Development roadmap

| Milestone | Scope | Status |
|---|---|---|
| M1 | Log records, parser, task creation, and ownership | Completed |
| M2 | File reader and dynamic input handling | Completed |
| M3 | Reusable bounded task queue | In progress (M3.2 sequential queue implemented; synchronization pending) |
| M4 | Configurable POSIX thread pool | Planned |
| M5 | Sequential and parallel log processing | Planned |
| M6 | Per-worker statistics and aggregation | Planned |
| M7 | Debugging, reliability, and sanitizer coverage | Continuous throughout |
| M8 | Benchmarking and performance analysis | Planned |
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

Documentation describes the implementation that exists today. Queue and worker ownership transitions remain future behaviour until those components are implemented.
