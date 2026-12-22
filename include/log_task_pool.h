#ifndef LOGFORGE_LOG_TASK_POOL_H
#define LOGFORGE_LOG_TASK_POOL_H

#include <stddef.h>

#include "log_task.h"

typedef struct log_task_pool log_task_pool_t;

typedef enum {
    LOG_TASK_POOL_OK = 0,
    LOG_TASK_POOL_INVALID_ARGUMENT,
    LOG_TASK_POOL_NO_MEMORY,
    LOG_TASK_POOL_BUSY,
    LOG_TASK_POOL_SYNC_ERROR
} log_task_pool_status_t;

/*
 * Creates a bounded pool containing capacity reusable task objects.
 *
 * Task structures are allocated with the pool. Each task's input buffer is
 * allocated lazily and retained when the task is released. Buffer storage can
 * grow when a later input is longer than the slot's current capacity.
 *
 * pool_out must be non-NULL and *pool_out must be NULL. The caller owns the
 * pool after successful creation and must eventually destroy it.
 */
log_task_pool_status_t log_task_pool_create(
    size_t capacity,
    log_task_pool_t **pool_out
);

/*
 * Acquires up to max_count reusable tasks.
 *
 * If the pool is empty, this function blocks until at least one task is
 * released. Once at least one slot is available, it returns immediately with
 * min(max_count, currently_available) tasks; it does not wait to fill the
 * requested batch.
 *
 * tasks_out must contain max_count NULL entries. On success, the caller
 * exclusively owns the returned tasks until releasing them. The acquired
 * tasks have parsed=false and a zeroed record. Their buffer allocations are
 * retained from previous uses, if any.
 *
 * acquired_count_out is set to zero on entry when non-NULL. A successful call
 * always acquires at least one task.
 */
log_task_pool_status_t log_task_pool_acquire_batch(
    log_task_pool_t *pool,
    size_t max_count,
    log_task_t **tasks_out,
    size_t *acquired_count_out
);

/*
 * Copies a raw input line into an acquired task's reusable buffer.
 *
 * The buffer grows only when required; its capacity is retained on subsequent
 * releases and acquisitions. The input must be a valid NUL-terminated string
 * and must not alias the task's current buffer. This operation does not parse
 * the input; call parse_log_task_with_status() when appropriate.
 *
 * The caller must have exclusive ownership of task for the duration of this
 * call. The task must have been acquired from this pool and not yet released.
 */
log_task_pool_status_t log_task_pool_set_input(
    log_task_pool_t *pool,
    log_task_t *task,
    const char *input
);

/*
 * Returns a batch of tasks to the pool.
 *
 * The operation validates the entire batch before changing ownership. Every
 * task must be a distinct, currently acquired task belonging to this pool.
 * On success, task buffers are retained, record pointers are cleared, parsed
 * is reset, and the slots become available to another acquirer.
 *
 * The caller must not access any task after a successful release. Do not call
 * destroy_log_task() for pooled tasks; release them through this function.
 */
log_task_pool_status_t log_task_pool_release_batch(
    log_task_pool_t *pool,
    log_task_t *const *tasks,
    size_t task_count
);

/* Returns the configured number of reusable task slots. */
size_t log_task_pool_capacity(const log_task_pool_t *pool);

/*
 * Destroys an idle pool and frees all retained input buffers.
 *
 * Returns LOG_TASK_POOL_BUSY without changing the pool if any tasks are still
 * acquired. The caller must also ensure no other thread is currently entering
 * or executing a pool API when destruction begins.
 */
log_task_pool_status_t log_task_pool_destroy(log_task_pool_t *pool);

#endif
