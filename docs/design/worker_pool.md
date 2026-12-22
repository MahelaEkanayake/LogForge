# Worker Pool Design

## 1. Purpose

The worker pool provides a reusable POSIX-thread execution layer for LogForge. It accepts independently owned `log_task_t` objects through a bounded FIFO queue and processes them concurrently using a fixed number of worker threads.

The worker pool builds on the M3 task queue rather than implementing another queue or another producer-consumer synchronization mechanism.

## 2. Architecture

```text
                 Application / Producer
                          |
                          | worker_pool_submit(task)
                          | or worker_pool_submit_batch(tasks)
                          v
                +---------------------+
                |     Worker Pool     |
                |                     |
                |  Bounded FIFO Queue |
                +---------------------+
                    |      |      |
                    v      v      v
                 Worker  Worker  Worker
                   0       1       N-1
                    |      |      |
                    v      v      v
                 Callback Callback Callback
                    |      |      |
                    v      v      v
                 Destroy  Destroy  Destroy
                  task     task     task
```

The application creates the pool with a worker count, queue capacity, callback and optional context. Batch-enabled creation also specifies a maximum worker batch size. Creation allocates resources but does not create threads. `worker_pool_start()` creates the worker threads.

A pool created by `worker_pool_create_with_batch_size()` has each worker repeatedly call the M8.5.2 blocking `task_queue_pop_batch()`. A successful pop transfers one or more task pointers from the queue to that worker. The worker invokes the existing callback once per task and destroys each task after its callback returns. A closed-and-empty queue causes the worker to exit. The queue batch operation removes only tasks currently available; it never waits to fill the requested batch.

The compatibility API `worker_pool_create()` retains the original single-task `task_queue_pop()` path. Both paths use the same callback and ownership rules. Each worker has a dedicated, preallocated task-pointer array sized to the configured batch size; the batch-enabled path reuses this storage rather than allocating a new pointer array for each batch.

## 3. Public API

The public interface is declared in `include/worker_pool.h`.

- `worker_pool_create()` creates a compatibility pool with a batch size of one.
- `worker_pool_create_with_batch_size()` creates a pool whose workers remove up to the configured number of currently available tasks per queue operation. `batch_size` must be in the range `[1, queue_capacity]`.
- `worker_pool_start()` creates the configured number of POSIX threads.
- `worker_pool_submit()` submits one task and preserves the original ownership contract.
- `worker_pool_submit_batch()` submits as many leading tasks as currently fit once at least one queue slot is free. It reports the exact accepted count.
- `worker_pool_shutdown()` closes the queue, allows accepted work to drain, and joins all successfully created workers.
- `worker_pool_destroy()` releases resources after the pool was never started or has been successfully stopped.

The implementation type is opaque to callers.

## 4. Worker lifecycle

The internal lifecycle states are:

| State | Meaning |
|---|---|
| `CREATED` | Resources exist; no worker threads have been created. |
| `STARTING` | `pthread_create()` calls are in progress. |
| `RUNNING` | All configured worker threads were created successfully. |
| `SHUTTING_DOWN` | The queue is closed and worker termination/join is in progress. |
| `STOPPED` | All successfully created worker threads have been joined. |

Normal lifecycle:

```text
CREATED -> STARTING -> RUNNING -> SHUTTING_DOWN -> STOPPED
```

A pool that is never started may be shut down directly:

```text
CREATED -> SHUTTING_DOWN -> STOPPED
```

If thread creation fails during startup, the implementation transitions to shutdown, closes the queue, joins every thread created successfully so far, and makes the pool non-restartable. `worker_pool_start()` reports `WORKER_POOL_THREAD_ERROR` for that failed startup. If cleanup itself fails, the pool remains in a state where the caller can retry `worker_pool_shutdown()`; it must not be destroyed until every created thread has been joined.

## 5. Thread creation and joining

Each worker has a stable argument record containing:

- a pointer to the owning pool;
- a worker identifier in the range `[0, worker_count)`;
- a pointer to that worker's private task-batch array.

The argument records and all batch arrays are allocated before any thread is created and remain valid until all workers have been joined. This avoids passing the address of a changing loop variable to multiple threads and avoids per-batch scratch-array allocation.

`pthread_create()` starts each worker at the worker routine. The creating thread continues independently. `pthread_join()` is used during shutdown to wait for each created worker to terminate before pool-owned memory is released.

The implementation records which threads were created and which were joined. This supports cleanup after partial startup and retrying a join if a join operation reports an error.

## 6. Task ownership

Task ownership follows the queue's M3 contract.

| Operation result | Owner of `log_task_t` |
|---|---|
| `worker_pool_submit()` returns `WORKER_POOL_OK` | Ownership transfers to the pool. A worker eventually owns and destroys the task. |
| `worker_pool_submit_batch()` accepts N tasks | Ownership of the first N task pointers transfers to the pool; remaining pointers stay caller-owned. |
| Submission returns an error | Ownership remains with the caller and the accepted count is zero. |
| Worker successfully pops a batch | Ownership of every returned task transfers from the queue to that worker. |
| Callback is executing | The worker owns the current task; the processing callback only borrows its pointer. |
| Processing callback returns (legacy pool) | The worker calls `destroy_log_task()` and clears that batch-array slot. |
| Processing callback returns (release-enabled pool) | The worker passes its dequeued batch to the configured release callback. On success, ownership transfers to the callback's owner. |

The callback must not free a task or retain its pointer after returning. The application must not access or destroy a task after successful submission. Batch inputs must contain non-NULL, distinct task pointers. The implementation validates non-NULL entries before queue insertion; pointer uniqueness is a caller precondition.

## 7. Backpressure and shutdown

The queue is bounded. When it is full, `worker_pool_submit()` blocks inside `task_queue_push()`. `worker_pool_submit_batch()` blocks only until at least one slot is free, then inserts as many leading tasks as currently fit and returns; it does not wait for the complete input batch to fit. The caller may submit the unaccepted suffix in a later call.

Shutdown closes the queue. Queue closure wakes producers blocked on a full queue; those submissions return `WORKER_POOL_CLOSED` and retain caller ownership of their tasks. Workers continue to drain tasks already accepted by the queue, including a final partial batch. Once the queue is closed and empty, workers exit and are joined.

Shutdown may race with submission. A submission that completes its queue insertion before closure is accepted and drained. A submission that encounters the closed queue fails without transferring ownership. Before destroying the pool, the application must prevent new API calls and ensure all outstanding submissions have returned.

## 8. Shared callback context and callback restrictions

The context pointer is borrowed, may be `NULL`, and is shared by all workers. The pool neither copies nor frees it. The application must keep the context alive until shutdown has completed and all submissions have returned. Concurrent access to mutable context data must be synchronized by the application.

Callbacks must return normally. A callback must not call `worker_pool_shutdown()` or `worker_pool_destroy()` on its own pool. It should not submit work to the same bounded pool: if every worker blocks trying to submit to a full queue, no worker remains available to consume queued tasks.

## 9. Synchronization and error reporting

A mutex protects the pool lifecycle state. The task queue uses its own mutex and condition variables for producer-consumer coordination. A multi-task queue insertion/removal updates several ring-buffer slots per mutex acquisition. The queue broadcasts to the opposite side when a batch changes multiple slots, allowing multiple blocked workers or producers to recheck availability. An atomic status stores the first unexpected queue error observed by a worker. Shutdown joins workers before returning the recorded worker error.

Lifecycle operations (`worker_pool_start()`, `worker_pool_shutdown()`, and `worker_pool_destroy()`) must be externally serialized. The caller must not destroy a pool while another thread is using its pointer.

## 10. Scope boundaries

The worker pool is a reusable execution mechanism. It does not yet implement log analytics, per-worker statistics, aggregation, file-reader integration, or command-line configuration. Those belong to later LogForge milestones.

## 11. Custom task release (M8.5.8.6)

The legacy constructors continue to destroy tasks with `destroy_log_task()`.
Release-enabled constructors accept a `worker_pool_release_batch_fn` and pass
completed worker batches to that callback. This supports tasks embedded in the
reusable task pool without invalid frees.

The release callback is thread-safe by contract and must be all-or-nothing: on
error it leaves every task in the batch unchanged. A failed batch remains
owned by the worker pool and is retried during shutdown. After workers join,
shutdown also routes any tasks left in the closed queue through the custom
release callback. A repeated `worker_pool_shutdown()` retries pending batches
if necessary. Destruction is rejected while custom-release tasks remain
pending. See [worker pool custom task release](worker_pool_release.md) for the
full ownership contract and recovery design.
