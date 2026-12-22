# Parallel Parsing Architecture — M8.5.7

## 1. Goal

The current producer reads each line, creates an independently owned task, and
parses the task before submitting it to the worker queue. This means record
parsing remains serial even when callback processing is parallel.

M8.5.7 investigates moving parsing into worker threads while preserving the
existing sequential and parsed-task parallel APIs.

## 2. Current pipeline

```text
Single producer
    -> getline()
    -> allocate one task block with trailing owned buffer
    -> copy line
    -> parse_log_line()
    -> submit parsed task
    -> worker callback and statistics
```

The parser is called by `create_log_task_with_status()`, which is called by
`log_reader_next()`. A worker therefore receives a task whose `record` is
already populated.

## 3. Target pipeline

```text
Single producer
    -> getline()
    -> allocate one raw-task block with trailing owned buffer
    -> copy line
    -> submit raw task batch
       -> worker 0: parse -> callback -> worker-local statistics
       -> worker 1: parse -> callback -> worker-local statistics
       -> worker N: parse -> callback -> worker-local statistics
```

This is a single-reader, multi-worker parsing pipeline. File reading and raw
task creation remain serial in this increment. It is not a multi-producer
reader architecture.

## 4. Raw task model

`log_task_t` owns its line buffer. A raw task starts with a zeroed record and
`parsed == false`. `parse_log_task_with_status()` parses that owned buffer in
place, fills the record's non-owning string pointers, and sets `parsed == true`.
The task and buffer must remain alive through the application callback and
statistics update.

The existing `create_log_task_with_status()` remains the parsed-task
constructor. It is implemented by creating a raw task and parsing it before
returning, so existing callers keep their current behaviour.

## 5. Reader modes

- `log_reader_next()` preserves its existing contract: it returns only parsed
  valid tasks and reports malformed syntax as `LOG_READER_INVALID_RECORD`.
- `log_reader_next_raw()` returns a task containing a copied, normalized line
  without validating log syntax. The caller is responsible for later parsing
  and invalid-record accounting.
- Both reader modes reject embedded NUL bytes before creating a task, because
  task buffers are represented as null-terminated C strings.
- Both modes strip LF/CRLF and preserve the ownership boundary between the
  reader's reusable `getline()` buffer and each returned task.

## 6. Concurrency and statistics requirements for worker integration

The worker-parsing integration must satisfy all of the following:

1. Only one worker may parse a given task. The queue transfers exclusive task
   ownership to one worker.
2. Parsing mutates only that task's owned buffer; there is no shared parser
   state.
3. A parse failure must skip the application callback and worker statistics.
4. Malformed-record counts must be updated with an atomic counter or another
   correctly synchronized mechanism because several workers may discover
   malformed records concurrently.
5. Valid records must reach the callback and worker-local statistics exactly
   once.
6. The producer must never reuse or free a task buffer after successful queue
   submission.
7. All accepted tasks must be drained or safely destroyed during shutdown.
8. Existing parsed-task APIs and their fault-injection/error contracts must
   remain unchanged.

The worker-parsing API defines `records_accepted` as the number of raw tasks
that pass syntax validation and become eligible for callback processing. Queue
submission alone does not increment this counter, because malformed raw lines
may also be submitted before their validity is known.

## 7. Worker-side processor API and counter semantics

M8.5.7.2 adds
`log_processor_run_parallel_batched_parsing()`. It retains the single-reader,
multiple-worker architecture and uses the existing batch queue and worker-pool
implementations. Its only processing-stage change is that raw task parsing
runs on the worker that owns the task.

For this API:

- `lines_read` counts every consumed line, including malformed records.
- `records_accepted` counts tasks that parse successfully and become eligible
  for the application callback. It does not count malformed raw tasks merely
  because they were submitted to the queue.
- `records_processed` counts callbacks that return normally.
- `invalid_records` counts syntax errors found by workers and embedded-NUL
  lines rejected by the raw reader.
- Malformed records do not invoke callbacks and do not update severity or
  service statistics.

The processor updates accepted and invalid counts atomically because several
workers may parse concurrently. The producer alone updates line count. All
worker counters and statistics are read or aggregated after pool shutdown.
The task-parse status atomic is reserved for unexpected task API failures;
ordinary malformed input is not a processor error.

## 8. Increment status

### M8.5.7.1 — Raw task and reader primitives

- [x] Raw task creation copies the input into independently owned storage.
- [x] Deferred parsing populates a task's record in place.
- [x] Existing parsed-task creation retains its behaviour.
- [x] `log_reader_next_raw()` defers syntax validation and owns each returned
  line buffer.
- [x] Embedded NUL bytes remain rejected by the reader.
- [x] Normal, ASan/UBSan, and TSan regression suites pass locally.

### M8.5.7.2 — Worker-side parsing integration

- [x] Add a separate worker-parsing processor API.
- [x] Parse each raw task on exactly one worker.
- [x] Skip callbacks and statistics for malformed records.
- [x] Count syntax errors concurrently and embedded-NUL reader errors once.
- [x] Preserve valid-record accepted counts and completed callback counts.
- [x] Compare severity and service results with sequential processing.
- [x] Exercise 4,096 distinct services in the high-cardinality regression.
- [x] Run normal, ASan/UBSan, and TSan suites on the user's local machine.

### M8.5.7.3 — Performance evaluation

- [x] Add a `worker-parsed` benchmark mode to the C harness.
- [x] Add a four-mode experiment runner using identical workload settings.
- [x] Add the `make benchmark-parsing` target and configurable output path.
- [x] Document CLI, CSV, and experiment-runner checks.
- [ ] Run the smoke matrix on the user's local machine.
- [ ] Run the full one-million-record matrix and analyze medians, throughput,
      speedup, and variability.
- [ ] Do not claim a speedup unless measurements support it.
