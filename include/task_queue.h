#ifndef LOGFORGE_TASK_QUEUE_H
#define LOGFORGE_TASK_QUEUE_H

#include <stddef.h>

#include "log_task.h"

/* Opaque bounded FIFO queue of log_task_t pointers. */
typedef struct task_queue task_queue_t;

typedef enum {
    TASK_QUEUE_OK = 0,
    TASK_QUEUE_FULL,
    TASK_QUEUE_EMPTY,
    TASK_QUEUE_INVALID_ARGUMENT,
    TASK_QUEUE_NO_MEMORY,
    TASK_QUEUE_OUTPUT_NOT_EMPTY,
    TASK_QUEUE_SYNC_ERROR,
    TASK_QUEUE_CLOSED
} task_queue_status_t;

/*
 * Create a bounded FIFO queue.
 *
 * capacity must be greater than zero and queue_out must point to NULL.
 * On success, the caller owns the queue and must eventually destroy it.
 */
task_queue_status_t task_queue_create(
    size_t capacity,
    task_queue_t **queue_out
);

/*
 * Nonblocking insertion.
 *
 * On success, ownership transfers to the queue. On failure, the caller
 * retains ownership. A NULL task is rejected. A closed queue rejects pushes.
 */
task_queue_status_t task_queue_try_push(
    task_queue_t *queue,
    log_task_t *task
);

/*
 * Blocking insertion. Waits while the queue is full and open.
 * If the queue closes before insertion, returns TASK_QUEUE_CLOSED and
 * ownership remains with the caller.
 */
task_queue_status_t task_queue_push(
    task_queue_t *queue,
    log_task_t *task
);

/*
 * Blocking batch insertion.
 *
 * Waits while the queue is full and open. Once at least one slot is
 * available, inserts as many leading tasks as fit and returns immediately;
 * it does not wait for the complete batch to fit. submitted_count_out is
 * always set to the number inserted (zero on failure). The first N task
 * pointers transfer to the queue on success; all remaining pointers remain
 * caller-owned. A closed queue returns TASK_QUEUE_CLOSED if no task from
 * this call was inserted.
 *
 * tasks must contain task_count non-NULL, distinct task pointers.
 * task_count must be greater than zero. submitted_count_out must be non-NULL.
 * The full input array is validated before any task is inserted.
 */
task_queue_status_t task_queue_push_batch(
    task_queue_t *queue,
    log_task_t *const *tasks,
    size_t task_count,
    size_t *submitted_count_out
);

/*
 * Nonblocking removal. Returns TASK_QUEUE_EMPTY when empty and open,
 * or TASK_QUEUE_CLOSED when closed and empty. task_out must point to NULL.
 * On success, ownership transfers to the caller.
 */
task_queue_status_t task_queue_try_pop(
    task_queue_t *queue,
    log_task_t **task_out
);

/*
 * Blocking removal. Waits while the queue is empty and open.
 * After close, queued tasks can still be drained; once empty, returns
 * TASK_QUEUE_CLOSED. task_out must point to NULL.
 */
task_queue_status_t task_queue_pop(
    task_queue_t *queue,
    log_task_t **task_out
);

/*
 * Blocking batch removal.
 *
 * Waits while the queue is empty and open. Once at least one task is
 * available, removes up to max_count tasks currently queued and returns;
 * it does not wait to fill the batch. A closed queue is drained normally,
 * and TASK_QUEUE_CLOSED is returned only when it is both closed and empty.
 * popped_count_out is always set to the number removed (zero on failure).
 * Ownership of the first N output pointers transfers to the caller.
 *
 * max_count must be greater than zero, tasks_out and popped_count_out must
 * be non-NULL, and every one of the max_count output slots must initially
 * contain NULL.
 */
task_queue_status_t task_queue_pop_batch(
    task_queue_t *queue,
    log_task_t **tasks_out,
    size_t max_count,
    size_t *popped_count_out
);

/*
 * Permanently close the queue, reject future pushes, and wake all waiters.
 * Repeated calls are safe. Consumers may drain tasks already queued.
 */
task_queue_status_t task_queue_close(task_queue_t *queue);

/* Retrieve current size under mutex protection; size_out must be non-NULL. */
task_queue_status_t task_queue_size(
    task_queue_t *queue,
    size_t *size_out
);

/* Capacity is immutable after creation. The queue must remain alive. */
size_t task_queue_capacity(const task_queue_t *queue);

/*
 * Destroy the queue and all tasks still owned by it.
 * The caller must close the queue and join every thread that could access
 * it before destruction. No thread may be waiting on its condition variables.
 * Passing NULL is safe.
 */
task_queue_status_t task_queue_destroy(task_queue_t *queue);

#endif
