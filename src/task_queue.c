#include <stdint.h>
#include <stdlib.h>

#include "task_queue.h"

struct task_queue {
    log_task_t **buffer;
    size_t capacity;
    size_t head;
    size_t tail;
    size_t count;
};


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

    if (capacity == 0) {
        return TASK_QUEUE_INVALID_ARGUMENT;
    }

    /* Prevent overflow in capacity * sizeof(*queue->buffer). */
    if (capacity > SIZE_MAX / sizeof(log_task_t *)) {
        return TASK_QUEUE_NO_MEMORY;
    }

    task_queue_t *queue = calloc(1, sizeof(*queue));
    if (queue == NULL) {
        return TASK_QUEUE_NO_MEMORY;
    }

    queue->buffer = calloc(capacity, sizeof(*queue->buffer));
    if (queue->buffer == NULL) {
        free(queue);
        return TASK_QUEUE_NO_MEMORY;
    }

    queue->capacity = capacity;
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

    if (queue->count == queue->capacity) {
        return TASK_QUEUE_FULL;
    }

    /* The queue takes ownership only after this insertion succeeds. */
    queue->buffer[queue->tail] = task;
    queue->tail = (queue->tail + 1) % queue->capacity;
    queue->count++;

    return TASK_QUEUE_OK;
}


task_queue_status_t task_queue_try_pop(
    task_queue_t *queue,
    log_task_t **task_out)
{
    if (task_out == NULL) {
        return TASK_QUEUE_INVALID_ARGUMENT;
    }

    /* Do not overwrite a pointer to a task the caller still owns. */
    if (*task_out != NULL) {
        return TASK_QUEUE_OUTPUT_NOT_EMPTY;
    }

    if (queue == NULL) {
        return TASK_QUEUE_INVALID_ARGUMENT;
    }

    if (queue->count == 0) {
        return TASK_QUEUE_EMPTY;
    }

    log_task_t *task = queue->buffer[queue->head];

    /* Clear the slot because ownership is leaving the queue. */
    queue->buffer[queue->head] = NULL;
    queue->head = (queue->head + 1) % queue->capacity;
    queue->count--;

    *task_out = task;

    return TASK_QUEUE_OK;
}


size_t task_queue_size(const task_queue_t *queue)
{
    if (queue == NULL) {
        return 0;
    }

    return queue->count;
}


size_t task_queue_capacity(const task_queue_t *queue)
{
    if (queue == NULL) {
        return 0;
    }

    return queue->capacity;
}


void task_queue_destroy(task_queue_t *queue)
{
    if (queue == NULL) {
        return;
    }

    /* Destroy every task still owned by the queue in logical FIFO order. */
    for (size_t i = 0; i < queue->count; i++) {
        size_t index = (queue->head + i) % queue->capacity;
        destroy_log_task(queue->buffer[index]);
        queue->buffer[index] = NULL;
    }

    free(queue->buffer);
    free(queue);
}
