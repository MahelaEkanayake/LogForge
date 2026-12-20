# Worker Pool Design

## 1. Purpose

The worker pool provides a reusable POSIX-thread execution layer for LogForge. It accepts independently owned `log_task_t` objects through a bounded FIFO queue and processes them concurrently using a fixed number of worker threads.

The worker pool builds on the M3 task queue rather than implementing another queue or another producer-consumer synchronization mechanism.

## 2. Architecture

```text
                 Application / Producer
                          |
                          | worker_pool_submit(task)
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

The application creates the pool with a worker count, queue capacity, callback and optional context. Creation allocates resources but does not create threads. `worker_pool_start()` creates the worker threads.

Each worker repeatedly calls the M3 blocking `task_queue_pop()`. A successful pop transfers task ownership from the queue to that worker. The worker invokes the callback and then destroys the task. A closed-and-empty queue causes the worker to exit.

## 3. Public API

The public interface is declared in `include/worker_pool.h`.

- `worker_pool_create()` validates arguments, allocates thread metadata, initializes the lifecycle mutex and creates the bounded task queue.
- `worker_pool_start()` creates the configured number of POSIX threads.
- `worker_pool_submit()` submits a task using the queue's blocking push operation.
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
- a worker identifier in the range `[0, worker_count)`.

The argument records are allocated before any thread is created and remain valid until all workers have been joined. This avoids passing the address of a changing loop variable to multiple threads.

`pthread_create()` starts each worker at the worker routine. The creating thread continues independently. `pthread_join()` is used during shutdown to wait for each created worker to terminate before pool-owned memory is released.

The implementation records which threads were created and which were joined. This supports cleanup after partial startup and retrying a join if a join operation reports an error.

## 6. Task ownership

Task ownership follows the queue's M3 contract.

| Operation result | Owner of `log_task_t` |
|---|---|
| `worker_pool_submit()` returns `WORKER_POOL_OK` | Ownership transfers to the pool. A worker eventually owns and destroys the task. |
| Submission returns any error | Ownership remains with the caller. |
| Worker successfully pops a task | Ownership transfers from the queue to that worker. |
| Callback is executing | The worker owns the task; the callback only borrows its pointer. |
| Callback returns | The worker calls `destroy_log_task()`. |

The callback must not free the task or retain its pointer after returning. The application must not access or destroy a task after successful submission.

## 7. Backpressure and shutdown

The queue is bounded. When it is full, `worker_pool_submit()` blocks inside `task_queue_push()` until space becomes available or the queue is closed.

Shutdown closes the queue. Queue closure wakes producers blocked on a full queue; those submissions return `WORKER_POOL_CLOSED` and retain caller ownership of their tasks. Workers continue to drain tasks already accepted by the queue. Once the queue is closed and empty, workers exit and are joined.

Shutdown may race with submission. A submission that completes its queue insertion before closure is accepted and drained. A submission that encounters the closed queue fails without transferring ownership. Before destroying the pool, the application must prevent new API calls and ensure all outstanding submissions have returned.

## 8. Shared callback context and callback restrictions

The context pointer is borrowed, may be `NULL`, and is shared by all workers. The pool neither copies nor frees it. The application must keep the context alive until shutdown has completed and all submissions have returned. Concurrent access to mutable context data must be synchronized by the application.

Callbacks must return normally. A callback must not call `worker_pool_shutdown()` or `worker_pool_destroy()` on its own pool. It should not submit work to the same bounded pool: if every worker blocks trying to submit to a full queue, no worker remains available to consume queued tasks.

## 9. Synchronization and error reporting

A mutex protects the pool lifecycle state. The task queue uses its own mutex and condition variables for producer-consumer coordination. An atomic status stores the first unexpected queue error observed by a worker. Shutdown joins workers before returning the recorded worker error.

Lifecycle operations (`worker_pool_start()`, `worker_pool_shutdown()`, and `worker_pool_destroy()`) must be externally serialized. The caller must not destroy a pool while another thread is using its pointer.

## 10. Scope boundaries

The worker pool is a reusable execution mechanism. It does not yet implement log analytics, per-worker statistics, aggregation, file-reader integration, or command-line configuration. Those belong to later LogForge milestones.
