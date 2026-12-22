# Worker Pool Custom Task Release — M8.5.8.6

## 1. Purpose

The worker pool historically destroys every task after its processing callback
returns. That behaviour is correct for independently allocated tasks, but it
is invalid for `log_task_t` objects embedded in a reusable task pool.

This change adds an optional batch-release callback while preserving the
existing `worker_pool_create()` and
`worker_pool_create_with_batch_size()` behaviour.

## 2. Public interface

The optional callback type is:

```c
typedef worker_pool_status_t (*worker_pool_release_batch_fn)(
    log_task_t *const *tasks,
    size_t task_count,
    void *context
);
```

The release-enabled constructors are:

- `worker_pool_create_with_release()` for the original single-task queue path;
- `worker_pool_create_with_batch_size_and_release()` for worker-side batch
  dequeue and batch release.

A successful callback return transfers ownership of every task in the batch
to the callback's owner. A non-success return must be all-or-nothing: it must
leave every task unchanged and ownership with the worker pool. The callback
may be invoked concurrently by different worker threads and must provide its
own synchronization.

## 3. Normal ownership lifecycle

```text
TASK POOL (free slot)
       |
       | acquire
       v
PRODUCER-OWNED
       |
       | successful worker_pool_submit[_batch]
       v
QUEUE-OWNED
       |
       | worker pop
       v
WORKER-OWNED
       |
       | process callback (borrows task)
       v
RELEASE CALLBACK
       |
       | successful callback
       v
TASK POOL (free slot)
```

For a legacy worker pool with no release callback, the final transition
remains `destroy_log_task()` exactly as before.

## 4. Release failures and recovery

A worker processes every task in its dequeued batch before invoking the custom
release callback. If release returns an error, the worker retains the complete
batch in its preallocated private pointer array and exits. It does not destroy
or clear those task pointers.

After all created workers have joined, `worker_pool_shutdown()` retries any
worker-owned pending batches. It also drains tasks that remain in the closed
queue and passes them to the same custom release callback. The latter tasks
were accepted by the queue but may not have been processed if an internal
worker/queue error caused workers to exit early.

If a release attempt still fails, shutdown returns the callback's status and
retains the pointers. The caller may correct the underlying issue and call
`worker_pool_shutdown()` again. `worker_pool_destroy()` refuses to destroy a
release-enabled pool while pending releases or queued tasks remain. This
prevents the queue destructor from incorrectly applying `destroy_log_task()`
to pooled task objects.

The callback must not partially release a batch and then return an error;
otherwise a retry could double-release tasks. The task-pool
`log_task_pool_release_batch()` API already provides all-or-nothing validation
and release semantics.

## 5. Synchronization and lifetime

The callback context is borrowed and shared among workers. For a task-pool
adapter, it normally points to a `log_task_pool_t`. The task pool's mutex
serializes slot ownership changes. The task pool must outlive the worker pool
and must not be destroyed until worker-pool shutdown has successfully returned
all accepted tasks.

The worker pool preallocates recovery pointer storage sized to the queue
capacity when a custom release callback is configured. Workers use their own
preallocated batch arrays; shutdown-only recovery uses separate storage after
all workers have joined.

Lifecycle operations remain externally serialized. The application must stop
new submissions and wait for all submit calls to return before destroying the
worker pool or its callback context.

## 6. Tests

`tests/test_worker_pool_release.c` verifies:

- batch processing followed by custom task-pool release;
- all released task slots can be acquired again;
- a one-shot release failure retains ownership and is retried;
- queued tasks left after a worker exits are returned to the task pool;
- the single-task custom-release constructor works;
- the full integration test runs under AddressSanitizer/UBSan and
  ThreadSanitizer.

This milestone adds the worker-pool release interface. The log processor does
not yet acquire pooled tasks; that integration and end-to-end benchmarking are
separate follow-up work.
