# Log Processor Test Plan

## 1. Purpose

This plan covers the M5 processing-engine integration between the file reader
and the worker pool. It tests sequential and parallel record dispatch, result
accounting, callback concurrency, ownership-sensitive shutdown, and argument
validation.

## 2. Test program and build targets

The tests are implemented in `tests/test_log_processor.c` and are included in
these Makefile targets:

| Target | Purpose |
|---|---|
| `build/tests/test_log_processor` | Normal processor tests. |
| `build/tests/test_log_processor_san` | AddressSanitizer and UndefinedBehaviorSanitizer. |
| `build/tests/test_log_processor_tsan` | ThreadSanitizer. |

The processor test binaries use GNU ld wrapping for `pthread_create()`,
`pthread_join()`, `malloc()`, and `calloc()` to inject deterministic worker
startup, shutdown, and allocation failures. These wrappers are applied only to
the processor test binaries; production APIs have no test-only hooks.

## 3. Functional coverage

### 3.1 Sequential processing

- Process valid records in input order.
- Skip malformed records and continue reading.
- Verify callback worker ID is zero.
- Verify line, accepted, processed, and invalid-record counts.
- Handle an empty file and a missing file.
- Reject invalid arguments and initialize the result structure.

### 3.2 Parallel processing

- Process a mixed input file with four workers and a bounded queue.
- Use a callback barrier to require all four workers to execute callbacks
  concurrently.
- Verify worker IDs are within the configured range and all workers run.
- Verify callback counts and severity distribution.
- Verify accepted tasks are drained before the processor returns.
- Reject invalid arguments and initialize the result structure.

### 3.3 Join-failure recovery and context lifetime

- Run a one-worker processor with one valid task.
- Hold the worker callback until shutdown has attempted a join.
- Use `--wrap=pthread_join` to make the first worker join call return an
  injected `EINVAL` without invoking the real join.
- Release the callback after the failure is observed.
- Verify the processor retries shutdown and the subsequent real join succeeds.
- Verify the callback context remains accessible until the worker terminates.
- Verify accepted and completed record counts are both one.

This is deterministic failure injection; it does not assert that a real
`pthread_join()` error is generally transient or that retrying every POSIX
join error is valid. It verifies the processor's bounded recovery path when
the join operation reports one one-shot failure and a later join succeeds.

### 3.4 Processor-level worker startup failure

- Inject failure on the first `pthread_create()` call.
- Verify cleanup when no worker was successfully created.
- Inject failure on the second `pthread_create()` call, after one worker starts.
- Verify partial startup rollback and joining of the worker that did start.
- Verify that the processor reports `LOG_PROCESSOR_WORKER_POOL_ERROR`.
- Verify that no records are read, accepted, or processed before startup succeeds.

### 3.5 Allocation failures and cleanup

- Fail the sequential reader-object `calloc()` and verify the processor returns
  `LOG_PROCESSOR_NO_MEMORY` with a zeroed result.
- Fail each task allocation stage while processing sequential input:
  task structure and task-owned input buffer. Repeat after one record has been
  processed to verify partial-result accounting is preserved.
- Fail each parallel initialization allocation in order: reader object,
  worker-pool object, worker thread array, worker argument array, worker join
  state array, task-queue object, and task-queue buffer.
- Verify each parallel initialization failure maps to
  `LOG_PROCESSOR_NO_MEMORY`, starts no callbacks, and leaves result counters
  zero. ASan leak detection checks cleanup of all allocations made before the
  injected failure.
- Fail task allocation on the second record in parallel mode. Verify the
  processor stops reading, returns `LOG_PROCESSOR_NO_MEMORY`, and drains the
  first task that was already accepted by the worker pool before returning.
- Confirm partial results report two lines read, one accepted record, and one
  completed callback for the second-record allocation-failure cases.

### 3.6 Combined producer and worker failure precedence

- Submit one valid record to a single-worker processor.
- Allow its callback to complete, then inject a worker queue-pop failure on the
  worker's next pop attempt.
- On the producer's next read attempt, inject a reader I/O error. A condition
  variable in the test harness orders the two injections so both failures occur
  in the same processing run without timing assumptions.
- Verify that the processor returns `LOG_PROCESSOR_IO_ERROR`, preserving the
  original producer-side error instead of replacing it with the later worker
  shutdown error.
- Verify that the previously accepted record completes, result counts remain
  `lines_read = 1`, `records_accepted = 1`, and `records_processed = 1`, and the
  task is destroyed exactly once.
- Run the scenario under normal execution, AddressSanitizer/UndefinedBehaviorSanitizer,
  and ThreadSanitizer to check both lifetime and synchronization behaviour.

This regression verifies the documented error-priority rule in
`docs/design/log_processor.md` when a producer-side failure and a worker-side
failure overlap. It does not claim that the processor can recover from a
persistent failure to join or safely destroy a worker pool; that condition
remains deliberately fail-fast.

## 4. Commands

Run from the repository root:

```bash
make clean
make test
make test-sanitize
make test-tsan
```

## 5. Verification performed for this repository update

| Verification | Result |
|---|---|
| Clean normal build and full `make test` suite | PASS |
| Processor one-shot `pthread_join()` failure test | PASS |
| Processor first-worker creation failure test | PASS |
| Processor partial worker creation failure test | PASS |
| Sequential and parallel processor allocation-failure injection | PASS |
| Parallel startup cleanup for all seven `calloc()` failure points | PASS |
| Parallel accepted-task draining after task allocation failure | PASS |
| Producer I/O error precedence over simultaneous worker shutdown error | PASS |
| Full AddressSanitizer/UndefinedBehaviorSanitizer suite | PASS |
| Full ThreadSanitizer suite | PASS |
| `git diff --check` | PASS |

These results describe the verification run performed while preparing this
repository update. Re-run the commands on the target development machine after
extracting the updated archive.

## 6. Coverage boundaries

- The join-failure test injects one failure and then allows a real join to
  succeed. It does not test persistent join failure; the processor's bounded
  cleanup policy treats inability to establish safe shutdown as fatal.
- Thread-startup rollback is tested both at the worker-pool level by the M4
  advanced tests and at the processor level through `pthread_create()` failure
  injection in `tests/test_log_processor.c`.
- Per-worker analytics, aggregation, benchmarking, and CLI integration are
  outside this test plan.
