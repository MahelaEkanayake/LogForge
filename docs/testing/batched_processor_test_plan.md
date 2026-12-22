# Batch-Enabled Log Processor Test Plan — M8.5.4

## 1. Purpose

Validate the `log_processor_run_parallel_batched()` entry point, including
record correctness, partial final batches, malformed input, per-worker
statistics aggregation, and argument validation. The original
`log_processor_run_parallel()` tests remain the regression coverage for the
single-task producer and queue path.

## 2. Functional coverage

The automated test in `tests/test_log_processor_batched.c` creates a temporary
fixture containing 23 valid records and two malformed lines. It compares the
batched results against sequential processing for batch sizes 1, 2, 4, 8, and
16 using four workers and a queue capacity of 32. The 23-record fixture
ensures that larger batch sizes exercise a final partial batch.

For every batch size, the test checks:

- Exact line, accepted-record, completed-callback, and invalid-record counts.
- Callback invocation count and worker-ID bounds.
- Identical aggregate record and severity counters.
- Identical per-service record and severity counters.
- Successful completion and result destruction.

Argument validation covers zero batch size, batch size greater than queue
capacity, zero workers, and zero queue capacity.

## 3. Existing ownership and concurrency coverage

The M8.5.2 queue tests cover partial batch insertion and ownership transfer.
The M8.5.3 worker-pool batch tests cover partial submission ownership,
concurrent worker execution, exact-once processing, and graceful draining.
The original M5 processor tests continue to cover reader errors, submission
failures, task ownership, worker failure, cleanup, and error precedence for the
single-task path.

## 4. Commands

Run from the repository root:

```bash
make test
make test-sanitize
make test-tsan
```

The batch-enabled processor test is included in all three suites.

## 5. Performance scope

These tests establish functional correctness only. They do not establish that
batching is faster. Batch-size performance comparisons are tracked separately
under M8.5.5 and must use the end-to-end benchmark methodology.
