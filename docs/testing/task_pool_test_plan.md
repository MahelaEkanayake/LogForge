# Reusable Task Pool Test Plan — M8.5.8.5

## 1. Purpose

Validate the standalone reusable task pool before integrating it with the
worker pool or processor. The test executable is `tests/test_log_task_pool.c`.

## 2. Build targets

| Target | Purpose |
|---|---|
| `build/tests/test_log_task_pool` | Functional, ownership, allocation-failure, blocking and concurrency tests. |
| `build/tests/test_log_task_pool_san` | AddressSanitizer and UndefinedBehaviorSanitizer. |
| `build/tests/test_log_task_pool_tsan` | ThreadSanitizer for concurrent acquisition, preparation, parsing and release. |

The test binary wraps `realloc()` to count buffer growth and inject one
allocation failure without adding test hooks to the production API.

## 3. Functional coverage

- Reject zero capacity, null output pointers, occupied output pointers, and
  invalid API arguments.
- Report the configured pool capacity.
- Acquire a partial batch when fewer than the requested number of slots are
  available.
- Require output task slots to be initially `NULL`.
- Reject pool destruction while any task remains acquired.
- Validate a release batch atomically; reject null, foreign, duplicate, and
  already released task pointers without partially releasing valid slots.
- Reuse the same task object and retained buffer after release/acquisition.
- Verify shorter input does not require another buffer growth operation.
- Verify longer input grows the buffer and can be parsed correctly.
- Inject `realloc()` failure and verify the previous buffer and parsed task
  contents remain valid and owned by the caller.
- Block acquisition when the pool is exhausted and wake it when a task is
  released.
- Stress concurrent acquire, input preparation, parsing, and release from
  multiple threads.

## 4. Ownership rules under test

- The pool owns each task slot and buffer for the pool's lifetime.
- A successful acquisition transfers exclusive use of the task to the caller.
- A successful release returns the task to the pool; the caller must not use
  it afterward.
- Pooled task pointers must not be passed to `destroy_log_task()`.
- A busy destroy attempt must leave the pool usable so outstanding tasks can
  be released and destruction retried.

## 5. Verification

The task-pool tests are included in `make test`, `make test-sanitize`, and
`make test-tsan`. The integration benchmark is intentionally deferred until a
later milestone adds pool-aware worker release and processor submission.
