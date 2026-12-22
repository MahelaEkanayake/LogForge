# Reusable Task Pool Test Plan — M8.5.8.5

## 1. Purpose

Validate the reusable task pool independently and establish the all-or-nothing
release contract required by the M8.5.8.6 worker-pool release callback. The main
processor integration remains a later milestone. The test executable is
`tests/test_log_task_pool.c`.

## 2. Build targets

| Target | Purpose |
|---|---|
| `build/tests/test_log_task_pool` | Functional, ownership, allocation-failure, blocking and concurrency tests. |
| `build/tests/test_log_task_pool_san` | AddressSanitizer and UndefinedBehaviorSanitizer. |
| `build/tests/test_log_task_pool_tsan` | ThreadSanitizer for concurrent acquisition, preparation, parsing and release. |

The test binary wraps `realloc()` to count buffer growth and inject one
allocation failure, and wraps `pthread_cond_broadcast()` to verify a release
synchronization failure leaves task ownership unchanged. These wrappers avoid
adding test hooks to the production API.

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
- Inject a condition-variable broadcast failure during batch release; verify
  the pool still reports an outstanding task, then retry the same batch and
  destroy the pool successfully.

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
`make test-tsan`. Worker release-interface tests are in `tests/test_worker_pool_release.c`.
End-to-end processor integration and benchmarking remain deferred.
