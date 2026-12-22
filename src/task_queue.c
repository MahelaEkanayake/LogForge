#include <errno.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>

#include "task_queue.h"

struct task_queue {
    log_task_t **buffer;
    size_t capacity;
    size_t head;
    size_t tail;
    size_t count;

    pthread_mutex_t mutex;
    pthread_cond_t not_empty;
    pthread_cond_t not_full;

    bool closed;
};

/*
 * If an unlock/signal/broadcast fails after queue state has changed, an
 * ordinary error return could make ownership ambiguous. Fail fast instead.
 */
static void unlock_or_abort(pthread_mutex_t *mutex)
{
    if (pthread_mutex_unlock(mutex) != 0) {
        abort();
    }
}

static void signal_or_abort(pthread_cond_t *condition)
{
    if (pthread_cond_signal(condition) != 0) {
        abort();
    }
}

static void broadcast_or_abort(pthread_cond_t *condition)
{
    if (pthread_cond_broadcast(condition) != 0) {
        abort();
    }
}

static void destroy_mutex_or_abort(pthread_mutex_t *mutex)
{
    if (pthread_mutex_destroy(mutex) != 0) {
        abort();
    }
}

static void destroy_condition_or_abort(pthread_cond_t *condition)
{
    if (pthread_cond_destroy(condition) != 0) {
        abort();
    }
}

static task_queue_status_t initialization_error_status(int error)
{
    return error == ENOMEM ? TASK_QUEUE_NO_MEMORY : TASK_QUEUE_SYNC_ERROR;
}

task_queue_status_t task_queue_create(
    size_t capacity,
    task_queue_t **queue_out)
{
    if (queue_out == NULL) {
        return TASK_QUEUE_INVALID_ARGUMENT;
    }

    if (*queue_out != NULL) {
        return TASK_QUEUE_OUTPUT_NOT_EMPTY;
    }

    if (capacity == 0U) {
        return TASK_QUEUE_INVALID_ARGUMENT;
    }

    if (capacity > SIZE_MAX / sizeof(log_task_t *)) {
        return TASK_QUEUE_NO_MEMORY;
    }

    task_queue_t *queue = calloc(1U, sizeof(*queue));
    if (queue == NULL) {
        return TASK_QUEUE_NO_MEMORY;
    }

    queue->buffer = calloc(capacity, sizeof(*queue->buffer));
    if (queue->buffer == NULL) {
        free(queue);
        return TASK_QUEUE_NO_MEMORY;
    }

    queue->capacity = capacity;

    int result = pthread_mutex_init(&queue->mutex, NULL);
    if (result != 0) {
        free(queue->buffer);
        free(queue);
        return initialization_error_status(result);
    }

    result = pthread_cond_init(&queue->not_empty, NULL);
    if (result != 0) {
        destroy_mutex_or_abort(&queue->mutex);
        free(queue->buffer);
        free(queue);
        return initialization_error_status(result);
    }

    result = pthread_cond_init(&queue->not_full, NULL);
    if (result != 0) {
        destroy_condition_or_abort(&queue->not_empty);
        destroy_mutex_or_abort(&queue->mutex);
        free(queue->buffer);
        free(queue);
        return initialization_error_status(result);
    }

    queue->closed = false;
    *queue_out = queue;
    return TASK_QUEUE_OK;
}

task_queue_status_t task_queue_try_push(
    task_queue_t *queue,
    log_task_t *task)
{
    if (queue == NULL || task == NULL) {
        return TASK_QUEUE_INVALID_ARGUMENT;
    }

    int result = pthread_mutex_lock(&queue->mutex);
    if (result != 0) {
        return TASK_QUEUE_SYNC_ERROR;
    }

    if (queue->closed) {
        unlock_or_abort(&queue->mutex);
        return TASK_QUEUE_CLOSED;
    }

    if (queue->count == queue->capacity) {
        unlock_or_abort(&queue->mutex);
        return TASK_QUEUE_FULL;
    }

    queue->buffer[queue->tail] = task;
    queue->tail = (queue->tail + 1U) % queue->capacity;
    queue->count++;

    signal_or_abort(&queue->not_empty);
    unlock_or_abort(&queue->mutex);
    return TASK_QUEUE_OK;
}

task_queue_status_t task_queue_push(
    task_queue_t *queue,
    log_task_t *task)
{
    if (queue == NULL || task == NULL) {
        return TASK_QUEUE_INVALID_ARGUMENT;
    }

    int result = pthread_mutex_lock(&queue->mutex);
    if (result != 0) {
        return TASK_QUEUE_SYNC_ERROR;
    }

    while (queue->count == queue->capacity && !queue->closed) {
        result = pthread_cond_wait(&queue->not_full, &queue->mutex);
        if (result != 0) {
            unlock_or_abort(&queue->mutex);
            return TASK_QUEUE_SYNC_ERROR;
        }
    }

    if (queue->closed) {
        unlock_or_abort(&queue->mutex);
        return TASK_QUEUE_CLOSED;
    }

    queue->buffer[queue->tail] = task;
    queue->tail = (queue->tail + 1U) % queue->capacity;
    queue->count++;

    signal_or_abort(&queue->not_empty);
    unlock_or_abort(&queue->mutex);
    return TASK_QUEUE_OK;
}

task_queue_status_t task_queue_push_batch(
    task_queue_t *queue,
    log_task_t *const *tasks,
    size_t task_count,
    size_t *submitted_count_out)
{
    if (submitted_count_out == NULL) {
        return TASK_QUEUE_INVALID_ARGUMENT;
    }

    *submitted_count_out = 0U;

    if (queue == NULL || tasks == NULL || task_count == 0U) {
        return TASK_QUEUE_INVALID_ARGUMENT;
    }

    /* Validate the complete input before changing queue ownership. */
    for (size_t i = 0U; i < task_count; i++) {
        if (tasks[i] == NULL) {
            return TASK_QUEUE_INVALID_ARGUMENT;
        }
    }

    int result = pthread_mutex_lock(&queue->mutex);
    if (result != 0) {
        return TASK_QUEUE_SYNC_ERROR;
    }

    while (queue->count == queue->capacity && !queue->closed) {
        result = pthread_cond_wait(&queue->not_full, &queue->mutex);
        if (result != 0) {
            unlock_or_abort(&queue->mutex);
            return TASK_QUEUE_SYNC_ERROR;
        }
    }

    if (queue->closed) {
        unlock_or_abort(&queue->mutex);
        return TASK_QUEUE_CLOSED;
    }

    size_t available = queue->capacity - queue->count;
    size_t submitted = task_count < available ? task_count : available;

    for (size_t i = 0U; i < submitted; i++) {
        queue->buffer[queue->tail] = tasks[i];
        queue->tail = (queue->tail + 1U) % queue->capacity;
    }

    queue->count += submitted;
    *submitted_count_out = submitted;

    if (submitted == 1U) {
        signal_or_abort(&queue->not_empty);
    } else {
        /* Wake enough consumers to make progress on the inserted batch. */
        broadcast_or_abort(&queue->not_empty);
    }

    unlock_or_abort(&queue->mutex);
    return TASK_QUEUE_OK;
}

task_queue_status_t task_queue_try_pop(
    task_queue_t *queue,
    log_task_t **task_out)
{
    if (task_out == NULL) {
        return TASK_QUEUE_INVALID_ARGUMENT;
    }

    if (*task_out != NULL) {
        return TASK_QUEUE_OUTPUT_NOT_EMPTY;
    }

    if (queue == NULL) {
        return TASK_QUEUE_INVALID_ARGUMENT;
    }

    int result = pthread_mutex_lock(&queue->mutex);
    if (result != 0) {
        return TASK_QUEUE_SYNC_ERROR;
    }

    if (queue->count == 0U) {
        task_queue_status_t status =
            queue->closed ? TASK_QUEUE_CLOSED : TASK_QUEUE_EMPTY;
        unlock_or_abort(&queue->mutex);
        return status;
    }

    log_task_t *task = queue->buffer[queue->head];
    queue->buffer[queue->head] = NULL;
    queue->head = (queue->head + 1U) % queue->capacity;
    queue->count--;

    *task_out = task;
    signal_or_abort(&queue->not_full);
    unlock_or_abort(&queue->mutex);
    return TASK_QUEUE_OK;
}

task_queue_status_t task_queue_pop(
    task_queue_t *queue,
    log_task_t **task_out)
{
    if (task_out == NULL) {
        return TASK_QUEUE_INVALID_ARGUMENT;
    }

    if (*task_out != NULL) {
        return TASK_QUEUE_OUTPUT_NOT_EMPTY;
    }

    if (queue == NULL) {
        return TASK_QUEUE_INVALID_ARGUMENT;
    }

    int result = pthread_mutex_lock(&queue->mutex);
    if (result != 0) {
        return TASK_QUEUE_SYNC_ERROR;
    }

    while (queue->count == 0U && !queue->closed) {
        result = pthread_cond_wait(&queue->not_empty, &queue->mutex);
        if (result != 0) {
            unlock_or_abort(&queue->mutex);
            return TASK_QUEUE_SYNC_ERROR;
        }
    }

    if (queue->count == 0U && queue->closed) {
        unlock_or_abort(&queue->mutex);
        return TASK_QUEUE_CLOSED;
    }

    log_task_t *task = queue->buffer[queue->head];
    queue->buffer[queue->head] = NULL;
    queue->head = (queue->head + 1U) % queue->capacity;
    queue->count--;

    *task_out = task;
    signal_or_abort(&queue->not_full);
    unlock_or_abort(&queue->mutex);
    return TASK_QUEUE_OK;
}

task_queue_status_t task_queue_pop_batch(
    task_queue_t *queue,
    log_task_t **tasks_out,
    size_t max_count,
    size_t *popped_count_out)
{
    if (popped_count_out == NULL) {
        return TASK_QUEUE_INVALID_ARGUMENT;
    }

    *popped_count_out = 0U;

    if (queue == NULL || tasks_out == NULL || max_count == 0U) {
        return TASK_QUEUE_INVALID_ARGUMENT;
    }

    /* Do not overwrite pointers that may already be owned by the caller. */
    for (size_t i = 0U; i < max_count; i++) {
        if (tasks_out[i] != NULL) {
            return TASK_QUEUE_OUTPUT_NOT_EMPTY;
        }
    }

    int result = pthread_mutex_lock(&queue->mutex);
    if (result != 0) {
        return TASK_QUEUE_SYNC_ERROR;
    }

    while (queue->count == 0U && !queue->closed) {
        result = pthread_cond_wait(&queue->not_empty, &queue->mutex);
        if (result != 0) {
            unlock_or_abort(&queue->mutex);
            return TASK_QUEUE_SYNC_ERROR;
        }
    }

    if (queue->count == 0U && queue->closed) {
        unlock_or_abort(&queue->mutex);
        return TASK_QUEUE_CLOSED;
    }

    size_t popped = max_count < queue->count ? max_count : queue->count;

    for (size_t i = 0U; i < popped; i++) {
        tasks_out[i] = queue->buffer[queue->head];
        queue->buffer[queue->head] = NULL;
        queue->head = (queue->head + 1U) % queue->capacity;
    }

    queue->count -= popped;
    *popped_count_out = popped;

    if (popped == 1U) {
        signal_or_abort(&queue->not_full);
    } else {
        /* Several slots became free; wake all blocked producers to recheck. */
        broadcast_or_abort(&queue->not_full);
    }

    unlock_or_abort(&queue->mutex);
    return TASK_QUEUE_OK;
}

task_queue_status_t task_queue_close(task_queue_t *queue)
{
    if (queue == NULL) {
        return TASK_QUEUE_INVALID_ARGUMENT;
    }

    int result = pthread_mutex_lock(&queue->mutex);
    if (result != 0) {
        return TASK_QUEUE_SYNC_ERROR;
    }

    queue->closed = true;
    broadcast_or_abort(&queue->not_empty);
    broadcast_or_abort(&queue->not_full);

    unlock_or_abort(&queue->mutex);
    return TASK_QUEUE_OK;
}

task_queue_status_t task_queue_size(
    task_queue_t *queue,
    size_t *size_out)
{
    if (size_out == NULL) {
        return TASK_QUEUE_INVALID_ARGUMENT;
    }

    *size_out = 0U;

    if (queue == NULL) {
        return TASK_QUEUE_INVALID_ARGUMENT;
    }

    int result = pthread_mutex_lock(&queue->mutex);
    if (result != 0) {
        return TASK_QUEUE_SYNC_ERROR;
    }

    *size_out = queue->count;
    unlock_or_abort(&queue->mutex);
    return TASK_QUEUE_OK;
}

size_t task_queue_capacity(const task_queue_t *queue)
{
    return queue == NULL ? 0U : queue->capacity;
}

task_queue_status_t task_queue_destroy(task_queue_t *queue)
{
    if (queue == NULL) {
        return TASK_QUEUE_OK;
    }

    /* Caller must have closed the queue and joined every user thread. */
    int result = pthread_mutex_lock(&queue->mutex);
    if (result != 0) {
        return TASK_QUEUE_SYNC_ERROR;
    }

    for (size_t i = 0U; i < queue->count; i++) {
        size_t index = (queue->head + i) % queue->capacity;
        destroy_log_task(queue->buffer[index]);
        queue->buffer[index] = NULL;
    }

    queue->head = 0U;
    queue->tail = 0U;
    queue->count = 0U;

    unlock_or_abort(&queue->mutex);

    destroy_condition_or_abort(&queue->not_empty);
    destroy_condition_or_abort(&queue->not_full);
    destroy_mutex_or_abort(&queue->mutex);

    free(queue->buffer);
    free(queue);
    return TASK_QUEUE_OK;
}
