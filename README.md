# LogForge

**LogForge** is a C-based log analytics engine under development, with planned sequential and multithreaded processing capabilities. The project is being developed as a systems-programming exercise in C, Linux, POSIX threads, memory management, concurrency, testing, and performance engineering.

> **Project status:** M1 (reusable log parsing and task management) is implemented, tested, and documented. The parser and task test suites pass with strict compiler warnings, AddressSanitizer, and UndefinedBehaviorSanitizer. The application entry point is still a development placeholder; file ingestion, the task queue, the worker pool, and end-to-end analytics have not yet been implemented.

## Goals

- Read and process large log files.
- Parse log records into structured fields.
- Classify records by severity and service.
- Calculate aggregate log statistics.
- Support sequential and multithreaded processing.
- Use a bounded producer-consumer queue and a configurable worker pool.
- Measure throughput, execution time, memory use, and worker scalability.
- Keep the implementation testable, documented, and reproducible.

## Initial log format

The initial record format is:

```text
timestamp|severity|service|message
```

Example:

```text
2026-12-17 17:20:00|ERROR|storage|Disk almost full
```

The current parser supports the uppercase severity values `DEBUG`, `INFO`, `WARNING`, and `ERROR`. See [the log format specification](docs/design/log_format.md) for the precise rules and current limitations.

## Technology

- C11
- GCC (or another C11-compatible compiler)
- Linux
- POSIX threads (`pthreads`) for the planned worker pool
- GNU Make for the application build

## Repository layout

```text
LogForge/
├── include/       # Public interfaces and shared types
├── src/           # Application implementation
├── tests/         # Unit and integration tests
├── experiments/   # Standalone learning exercises
├── docs/          # Design, testing, and engineering documentation
├── benchmarks/    # Benchmark tools and recorded results
└── Makefile       # Application build rules
```

The exact set of files will grow as milestones are implemented. Experiments are kept separate from production application code. The current `src/main.c` only prints a development-environment initialization message; it is not yet the log-processing application.

## M1: reusable parsing and task management — completed

M1 introduces these components:

- `log_record_t`: the parsed, structured view of one log record.
- `parse_log_level()`: maps a supported severity string to `log_level_t`.
- `parse_log_line()`: splits a mutable input line in place and populates a `log_record_t`.
- `log_task_t`: owns an independent copy of the input line and contains the parsed record.
- `create_log_task()` / `destroy_log_task()`: create and release task-owned memory.

### Build the application placeholder

Run these commands from the repository root:

```bash
make clean
make
./build/logforge
```

The current executable prints a development-environment initialization message. Building it does not yet run log analytics.

### Build and run M1 tests

Run these commands from the repository root:

```bash
gcc -Wall -Wextra -Wpedantic -Werror -std=c11 \
    -Iinclude src/log_parser.c tests/test_log_parser.c \
    -o /tmp/test_log_parser
/tmp/test_log_parser
```

```bash
gcc -Wall -Wextra -Wpedantic -Werror -std=c11 \
    -Iinclude src/log_parser.c src/log_task.c tests/test_log_task.c \
    -o /tmp/test_log_task
/tmp/test_log_task
```

### Run both test suites with sanitizers

```bash
gcc -Wall -Wextra -Wpedantic -Werror -std=c11 \
    -g -fsanitize=address,undefined \
    -fno-omit-frame-pointer \
    -Iinclude src/log_parser.c tests/test_log_parser.c \
    -o /tmp/test_log_parser_san
ASAN_OPTIONS=detect_leaks=1 /tmp/test_log_parser_san
```

```bash
gcc -Wall -Wextra -Wpedantic -Werror -std=c11 \
    -g -fsanitize=address,undefined \
    -fno-omit-frame-pointer \
    -Iinclude src/log_parser.c src/log_task.c tests/test_log_task.c \
    -o /tmp/test_log_task_san
ASAN_OPTIONS=detect_leaks=1 /tmp/test_log_task_san
```

The M1 parser and task test suites, including these sanitizer builds, were executed successfully on 2026-12-18. See [the M1 test plan](docs/testing/m1_test_plan.md) for the test matrix and verification record. These are manual test commands; the Makefile does not yet provide a unified test target.

## Architecture and design documentation

- [Log format specification](docs/design/log_format.md)
- [Log parser design](docs/design/log_parser.md)
- [Log task and memory ownership](docs/design/log_task_ownership.md)
- [M1 test plan](docs/testing/m1_test_plan.md)
- [ADR-001: In-place parsing](docs/decisions/ADR-001-in-place-parsing.md)
- [ADR-002: Task-owned input buffer](docs/decisions/ADR-002-task-owned-input-buffer.md)
- [Complete documentation index](docs/README.md)

## Development roadmap

| Milestone | Scope | Status |
|---|---|---|
| M1 | Log records, parser, dynamic task creation and ownership | Completed |
| M2 | File reader and dynamic input handling | Planned |
| M3 | Reusable bounded task queue | Planned |
| M4 | Configurable POSIX thread pool | Planned |
| M5 | Sequential and parallel log processing | Planned |
| M6 | Per-worker statistics and aggregation | Planned |
| M7 | Tests, error handling, debugging and sanitizers | Ongoing throughout |
| M8 | Benchmarking and performance analysis | Planned |
| M9 | Build, release, and complete engineering documentation | Planned |

## Engineering workflow

Each milestone follows this cycle:

1. Learn the relevant C/Linux/systems concepts.
2. Design the component and document its interface and ownership rules.
3. Implement the component.
4. Test normal cases, error cases, and relevant memory/concurrency properties.
5. Update the engineering documentation.
6. Review the complete change set.
7. Commit the tested milestone with a descriptive Git message.

Documentation describes the implementation that exists today. Planned queue and worker ownership transitions are explicitly labelled as future behaviour until those components are implemented.
