# Worker Pool Test Plan

## 1. Purpose

This plan records verification for the M4 worker-pool implementation, its M8.5.3 batch extension, and the M8.5.8.6 custom task-release interface. It covers normal lifecycle behavior, task ownership, concurrent execution, shutdown, release retries, and selected failure paths.

## 2. Test programs

| Test source | Focus |
|---|---|
| `tests/test_worker_pool.c` | API validation, ownership, multiple workers, worker IDs, graceful drain, idle shutdown, and never-started shutdown. |
| `tests/test_worker_pool_advanced.c` | Shutdown of a blocked producer and rollback after injected `pthread_create()` failures. |
| `tests/test_worker_pool_batch.c` | Batch API validation, partial ownership transfer, concurrent worker participation and shutdown draining. |
| `tests/test_worker_pool_release.c` | Custom release callback, reusable task-pool integration, all-or-nothing failure retry, queued-task recovery and single-task custom release. |

The advanced test uses GNU linker wrapping (`-Wl,--wrap`) for `pthread_create()` and `pthread_cond_wait()`. This injects deterministic thread-creation failures and observes the producer entering the full-queue wait without adding test-only hooks to the production API.

## 3. Functional coverage

### 3.1 API validation and ownership

- Reject zero worker count and zero queue capacity.
- Reject a `NULL` callback.
- Reject a `NULL` pool output and a non-`NULL` initial output pointer.
- Reject `NULL` pool arguments to lifecycle functions.
- Reject submission before pool startup.
- Verify that a rejected task remains caller-owned and can be destroyed by the caller.
- Verify that a rejected post-shutdown submission remains caller-owned.

### 3.2 Concurrent execution

- Start a pool with four workers.
- Submit twelve tasks.
- Use a condition-variable barrier in the callback to require all four workers to be active concurrently.
- Check worker IDs are within the configured range and all four worker IDs are observed.
- Check all twelve accepted tasks are processed before shutdown returns.
- Check the maximum number of simultaneous callbacks reaches four.
- Check destroying a running pool is rejected.

### 3.3 Shutdown behavior

- Shut down idle workers blocked in queue pop.
- Shut down a pool that was created but never started.
- Verify repeated shutdown is harmless.
- Verify a pool cannot be restarted after it has been started or shut down.

### 3.4 Blocked producer during shutdown

- Use a one-worker pool with queue capacity one.
- Hold the worker inside a callback and fill the queue's single waiting slot.
- Start another producer and observe it block in the queue's `not_full` condition wait.
- Begin shutdown and verify queue closure wakes that producer.
- Verify the blocked submission returns `WORKER_POOL_CLOSED` and the producer retains and destroys its task.
- Release the callback and verify shutdown joins the worker after both previously accepted tasks have been processed.

### 3.5 Batch-enabled worker-pool behavior

- Reject a zero batch size and a batch size larger than queue capacity.
- Verify a batch submission before start reports zero accepted tasks and leaves ownership with the caller.
- Reject a batch containing a NULL task before any task is accepted.
- Hold the only worker in a callback, submit a batch larger than the available queue capacity, and verify the reported accepted count equals the available slots.
- Verify the caller destroys only the unaccepted suffix, while the pool processes and destroys the accepted prefix exactly once.
- Verify submission after shutdown returns `WORKER_POOL_CLOSED` with an accepted count of zero.
- Submit enough work to a three-worker batch-enabled pool and use a callback barrier to verify all workers participate.
- Verify shutdown drains all accepted batched work before returning.


### 3.6 Partial thread-creation failure

Use the linker wrapper to force `pthread_create()` to return `EAGAIN`:

- Fail on the first create call: no worker is created; startup rolls back safely.
- Fail on the second create call: one worker has been created; startup closes the queue and joins that worker.
- Verify shutdown can be called after startup rollback.
- Verify the pool cannot be restarted and can be destroyed after cleanup.

### 3.7 Custom task release (M8.5.8.6)

- Verify the legacy constructors continue to destroy independently allocated
  tasks through `destroy_log_task()`.
- Configure `worker_pool_create_with_batch_size_and_release()` with a task-pool
  release adapter and verify processed batches return to the reusable pool.
- Reacquire the complete task-pool capacity after shutdown to prove task slots
  were returned and remain reusable.
- Configure a release adapter to fail twice without changing ownership.
- Verify the first shutdown reports the release error and destruction is
  rejected while tasks remain pending.
- Retry shutdown after the release adapter recovers; verify the worker-held
  failed batch and accepted tasks still in the closed queue are returned to
  the task pool.
- Verify `worker_pool_create_with_release()` preserves the single-task queue
  path while using the custom release callback.


## 4. Commands

Run the complete project suite from the repository root:

```bash
make clean
make
make test
make test-sanitize
make test-tsan
```

The Makefile builds and executes normal tests, AddressSanitizer/UndefinedBehaviorSanitizer tests, and ThreadSanitizer tests.

## 5. Recorded verification result

The reported local run completed successfully:

| Verification | Result |
|---|---|
| Clean application build | PASS |
| M1–M3 regression tests | PASS |
| Standard worker-pool tests | PASS |
| Advanced worker-pool tests | PASS |
| Batch worker-pool tests | PASS |
| Custom task-release tests | PASS |
| AddressSanitizer and leak detection | PASS |
| UndefinedBehaviorSanitizer | PASS |
| ThreadSanitizer queue test | PASS |
| ThreadSanitizer worker-pool tests | PASS |
| ThreadSanitizer advanced worker-pool tests | PASS |
| ThreadSanitizer batch worker-pool tests | PASS |
| ThreadSanitizer custom task-release tests | PASS |

The advanced tests specifically passed for blocked-producer wakeup during shutdown, failure on the first thread creation, and failure after one worker had already been created.

## 6. Known coverage boundaries

- The tests inject thread-creation failures, but do not inject failures from every pthread mutex, condition-variable, or join operation.
- The callback contract requires normal return; callback cancellation, process termination, and non-local jumps are outside the pool's supported behavior.
- The GNU linker-wrapping test target is intended for the current GCC/GNU ld Linux environment and may need adaptation on other toolchains.
- The custom-release worker-pool interface is tested directly with the reusable task pool, but the main log processor is not yet integrated with pooled task acquisition.
