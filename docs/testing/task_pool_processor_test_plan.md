# Reusable Task-Pool Processor Test Plan

## Coverage

The integration test `tests/test_log_processor_task_pool.c` exercises the new
`log_processor_run_parallel_batched_parsing_with_task_pool()` API.

### Functional checks

- Compare pooled processing with sequential processing.
- Compare line, accepted-record, processed-record and invalid-record counts.
- Compare severity aggregates and per-service statistics.
- Exercise batch sizes 1, 4 and 8.
- Exercise task-pool capacities equal to and greater than batch size.
- Verify every callback receives a valid worker ID.
- Verify empty-file handling.
- Verify argument rejection when task-pool capacity is smaller than batch size.
- Include malformed records, invalid severity, empty service, embedded NUL,
  and a long message that causes a reusable input buffer to grow.
- Exercise the reader's borrowed-line API and verify CRLF trimming and line
  buffer lifetime.
- Inject a task-buffer `realloc()` failure and verify the acquired slot is
  returned before processor cleanup.

## Commands

```sh
make clean
make test
make test-sanitize
make test-tsan
```

## Acceptance criteria

All existing regression suites must continue to pass. The pooled processor
must produce the same observable counts and statistics as sequential
processing for the same fixture. AddressSanitizer/UndefinedBehaviorSanitizer
must report no memory errors, and ThreadSanitizer must report no data races.

Performance is not an acceptance criterion for this integration milestone.
It is evaluated separately with repeated benchmark runs after the functional
and concurrency behaviour is stable.
