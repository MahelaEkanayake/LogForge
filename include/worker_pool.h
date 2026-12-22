#ifndef LOGFORGE_WORKER_POOL_H
#define LOGFORGE_WORKER_POOL_H

#include <stddef.h>

#include "log_task.h"

/* Opaque worker-pool implementation. */
typedef struct worker_pool worker_pool_t;

/* Results returned by worker-pool operations and release callbacks. */
typedef enum {
    WORKER_POOL_OK = 0,
    WORKER_POOL_INVALID_ARGUMENT,
    WORKER_POOL_NO_MEMORY,
    WORKER_POOL_NOT_STARTED,
    WORKER_POOL_ALREADY_STARTED,
    WORKER_POOL_CLOSED,
    WORKER_POOL_NOT_SHUTDOWN,
    WORKER_POOL_THREAD_ERROR,
    WORKER_POOL_QUEUE_ERROR,
    WORKER_POOL_SYNC_ERROR,
    WORKER_POOL_RELEASE_ERROR
} worker_pool_status_t;

/*
 * Task-processing callback.
 *
 * The pool invokes this function from a worker thread. Multiple workers may
 * invoke the callback concurrently. The callback borrows task for the
 * duration of the call; it must not free or retain the task pointer.
 *
 * worker_id is unique within the pool in [0, worker_count). context is a
 * borrowed pointer shared by all workers. The caller must keep it alive until
 * shutdown has completed and all submissions have returned, and must
 * synchronize concurrent access to mutable context data.
 *
 * Callbacks must return normally. A callback must not shut down or destroy
 * its own pool. It should not submit work to the same bounded pool: if every
 * worker blocks submitting to a full queue, no worker remains available to
 * consume queued tasks.
 */
typedef void (*worker_pool_process_fn)(
    log_task_t *task,
    size_t worker_id,
    void *context
);

/*
 * Optional task-release callback. It is invoked after a worker has processed
 * a batch. Multiple workers may invoke it concurrently.
 *
 * On WORKER_POOL_OK, the callback has accepted ownership of every task in the
 * batch. On any non-OK result, it must leave the entire batch unchanged and
 * ownership remains with the worker pool. The pool retains those pointers and
 * retries release during shutdown; if a retry still fails, call shutdown
 * again after the underlying problem has been corrected. The callback must
 * therefore implement all-or-nothing release semantics. A release callback
 * must not shut down or destroy its own worker pool.
 *
 * context is the same borrowed, shared context supplied at pool creation.
 */
typedef worker_pool_status_t (*worker_pool_release_batch_fn)(
    log_task_t *const *tasks,
    size_t task_count,
    void *context
);

/*
 * Creates a worker pool.
 *
 * worker_count and queue_capacity must be greater than zero; process_fn must
 * not be NULL; pool_out must be non-NULL and *pool_out must be NULL.
 *
 * context may be NULL. The pool borrows context; it does not copy or free it.
 * Creation allocates the pool and queue but creates no worker threads.
 *
 * On success, *pool_out receives the new pool. On failure, *pool_out remains
 * NULL and ownership of context remains with the caller.
 */
worker_pool_status_t worker_pool_create(
    size_t worker_count,
    size_t queue_capacity,
    worker_pool_process_fn process_fn,
    void *context,
    worker_pool_t **pool_out
);

/*
 * Creates a batch-enabled worker pool.
 *
 * batch_size is the maximum number of tasks each worker removes from the
 * queue in one operation. It must be greater than zero and no larger than
 * queue_capacity. Each worker receives a preallocated task-pointer array of
 * this size, so workers do not allocate memory for each queue batch.
 *
 * worker_count, queue_capacity, batch_size, process_fn and pool_out follow
 * the same validation and ownership rules as worker_pool_create().
 */
worker_pool_status_t worker_pool_create_with_batch_size(
    size_t worker_count,
    size_t queue_capacity,
    size_t batch_size,
    worker_pool_process_fn process_fn,
    void *context,
    worker_pool_t **pool_out
);

/*
 * Creates a single-task worker pool with a custom batch-release callback.
 * Existing worker_pool_create() retains its destroy_log_task() behaviour.
 */
worker_pool_status_t worker_pool_create_with_release(
    size_t worker_count,
    size_t queue_capacity,
    worker_pool_process_fn process_fn,
    worker_pool_release_batch_fn release_batch_fn,
    void *context,
    worker_pool_t **pool_out
);

/*
 * Creates a batch-enabled worker pool with a custom task-release callback.
 * On successful shutdown, all accepted tasks have been transferred to the
 * callback. If release fails, shutdown returns the callback's status and
 * retains task pointers for a later shutdown retry. The callback context must
 * remain valid until shutdown succeeds and the pool is destroyed.
 */
worker_pool_status_t worker_pool_create_with_batch_size_and_release(
    size_t worker_count,
    size_t queue_capacity,
    size_t batch_size,
    worker_pool_process_fn process_fn,
    worker_pool_release_batch_fn release_batch_fn,
    void *context,
    worker_pool_t **pool_out
);

/*
 * Starts the worker threads. May be called only once after successful
 * creation. A repeated call, or a call after shutdown, returns
 * WORKER_POOL_ALREADY_STARTED.
 *
 * If pthread_create() fails partway through startup, the implementation
 * closes the queue and joins every thread it successfully created. If cleanup
 * itself encounters an error, the caller should retry worker_pool_shutdown()
 * before attempting destruction. The pool cannot be restarted.
 */
worker_pool_status_t worker_pool_start(worker_pool_t *pool);

/*
 * Submits a task to the pool. The pool must be running.
 *
 * Submission blocks while the bounded queue is full. If shutdown closes the
 * queue first, submission wakes and returns WORKER_POOL_CLOSED.
 *
 * On success, ownership transfers to the pool. After processing, the task is
 * destroyed with destroy_log_task() for a legacy pool, or passed to the custom
 * release callback for a release-enabled pool. On failure, ownership remains
 * with the caller. A NULL task returns INVALID_ARGUMENT; submission before
 * start returns NOT_STARTED.
 *
 * After successful submission, the caller must not access or destroy task.
 */
worker_pool_status_t worker_pool_submit(
    worker_pool_t *pool,
    log_task_t *task
);

/*
 * Submits a batch of tasks. The operation blocks only while the queue is full;
 * once at least one slot is available, it inserts as many leading tasks as
 * currently fit and returns. submitted_count_out is set to the number
 * accepted (zero on failure). Ownership of the first N tasks transfers to the
 * pool; the caller retains ownership of all remaining tasks.
 *
 * tasks must contain task_count non-NULL, distinct pointers, and
 * task_count must be greater than zero. submitted_count_out must be non-NULL.
 * The pool must be running.
 */
worker_pool_status_t worker_pool_submit_batch(
    worker_pool_t *pool,
    log_task_t *const *tasks,
    size_t task_count,
    size_t *submitted_count_out
);

/*
 * Closes the queue and joins all worker threads. Tasks accepted before the
 * queue was closed are drained before workers exit, barring an internal queue
 * failure. A pool that was created but never started may also be shut down.
 * Repeated calls after successful shutdown return OK (or report a worker's
 * previously recorded internal queue error).
 *
 * Calls to start, shutdown, and destroy must be externally serialized.
 * Shutdown may race with submit: closing the queue wakes blocked submitters.
 * Before destroying the pool, the application must stop new API calls and
 * ensure every outstanding submission has returned.
 */
worker_pool_status_t worker_pool_shutdown(worker_pool_t *pool);

/*
 * Releases the pool's resources. The pool may be destroyed if it was never
 * started, or after worker_pool_shutdown() has joined every created thread.
 * While the pool is starting, running, or shutting down, this returns
 * WORKER_POOL_NOT_SHUTDOWN without releasing resources.
 *
 * The caller must ensure no other thread is concurrently using the pool.
 * After success, the pool pointer is invalid and must not be used again.
 */
worker_pool_status_t worker_pool_destroy(worker_pool_t *pool);

#endif /* LOGFORGE_WORKER_POOL_H */
