# Command-Line Interface Design

## 1. Purpose

The command-line interface connects the LogForge application entry point
(`src/main.c`) to the sequential and parallel processing APIs. It provides an
explicit interface for selecting an input file and processing mode, displays
processed records, and reports processor totals and per-service statistics.

## 2. Invocation

```text
logforge --input PATH [OPTIONS]

Options:
  -i, --input PATH             Input log file (required)
  -m, --mode MODE              sequential (default) or parallel
  -w, --workers COUNT          Worker threads for parallel mode
  -q, --queue-capacity COUNT   Bounded queue capacity for parallel mode
  -h, --help                   Show help
```

The input path is required. Sequential mode is the default. Parallel mode
defaults to four workers and a queue capacity of 64. Worker and queue options
are rejected unless parallel mode is selected. Counts must be positive
base-10 integers that fit in `size_t`; signs, whitespace, suffixes, zero, and
overflow are rejected.

Each option may be specified at most once. The CLI accepts both the long and
short option forms shown above. Options use a separate argument value; forms
such as `--input=PATH` are not supported.

## 3. Processing behaviour

- Sequential mode calls `log_processor_run_sequential()`.
- Parallel mode calls `log_processor_run_parallel()` with the selected worker
  count and bounded queue capacity.
- The callback writes each parsed record to standard output as one formatted
  line: `timestamp SEVERITY [service] message`.
- Sequential output follows input order. Parallel output follows callback
  completion order and is not guaranteed to match input order.
- Malformed records are skipped by the processor and included in the final
  invalid-record count. Their presence does not by itself make the command
  fail.
- After processing, the CLI prints lines read, records accepted, records
  processed, invalid records, and the number of distinct services.
- The CLI then prints one line per service containing its total record count
  and DEBUG, INFO, WARNING, and ERROR counts. Rows follow hash-table slot
  traversal order; they are not ranked by record or error count.
- Parallel mode also reports the configured worker count and queue capacity.
- If processing fails, the CLI reports the processor error and any available
  partial result counts to standard error.

The callback emits one `fprintf()` operation per complete record line. POSIX
stdio stream locking prevents concurrent worker callbacks from interleaving
individual calls to the same `stdout` stream. The CLI does not maintain shared
mutable analytics state. Severity and per-service aggregation are performed
inside the processing engine; the CLI renders the per-service results after
processing completes.

## 4. Exit status

| Exit status | Meaning |
|---:|---|
| `0` | Help displayed or processing completed successfully. |
| `1` | Input, processing, worker-pool, or standard-output failure. |
| `2` | Invalid CLI syntax or configuration. |

A missing or unreadable input path is a processing error and returns `1`.
Malformed input records are counted and skipped; processing can still return
`0` when the file itself is read successfully.

## 5. Scope boundaries

The CLI provides configuration, record display, processing totals, and
per-service severity summaries. It does not yet rank services by error count,
provide JSON output, or include benchmark reporting. Those are separate future
work; benchmarking is tracked under M8.
