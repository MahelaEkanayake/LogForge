#ifndef LOGFORGE_TASK_QUEUE_H
#define LOGFORGE_TASK_QUEUE_H

#include <stddef.h>

#include "log_task.h"

/*
 * Opaque bounded FIFO queue of log_task_t pointers.
 *
 * M3.2 implementation note: this version is sequential and is NOT thread-safe.
 * Mutex and condition-variable synchronization will be added in a later stage.
 */
typedef struct task_queue task_queue_t;

typedef enum {
    TASK_QUEUE_OK = 0,
    TASK_QUEUE_FULL,
    TASK_QUEUE_EMPTY,
    TASK_QUEUE_INVALID_ARGUMENT,
    TASK_QUEUE_NO_MEMORY,
    TASK_QUEUE_OUTPUT_NOT_EMPTY
} task_queue_status_t;

/*
 * Create a bounded queue.
 *
 * capacity must be greater than zero. queue_out must point to NULL.
 * On success, the caller owns the returned queue and must eventually destroy it.
 */
task_queue_status_t task_queue_create(
    size_t capacity,
    task_queue_t **queue_out
);

/*
 * Insert a non-NULL task.
 *
 * On success, ownership transfers from the caller to the queue.
 * On failure (including TASK_QUEUE_FULL), the caller retains ownership.
 * A task pointer must not be inserted into a queue more than once.
 */
task_queue_status_t task_queue_try_push(
    task_queue_t *queue,
    log_task_t *task
);

/*
 * Remove the oldest task.
 *
 * task_out must point to NULL. On success, ownership transfers from the queue
 * to the caller, who must eventually call destroy_log_task().
 * The queue is unchanged when the operation fails.
 */
task_queue_status_t task_queue_try_pop(
    task_queue_t *queue,
    log_task_t **task_out
);

/* Return the number of queued tasks, or zero for a NULL queue. */
size_t task_queue_size(const task_queue_t *queue);

/* Return the queue capacity, or zero for a NULL queue. */
size_t task_queue_capacity(const task_queue_t *queue);

/*
 * Destroy the queue and all tasks still owned by it.
 * Tasks already removed by task_queue_try_pop() are not affected.
 * Passing NULL is safe.
 */
void task_queue_destroy(task_queue_t *queue);

#endif
