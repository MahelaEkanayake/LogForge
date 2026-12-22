#include "log_task_pool.h"

#include <pthread.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* log_task_t is deliberately the first member so a task pointer identifies
 * the containing reusable slot. */
typedef struct {
    log_task_t task;
    char *buffer;
    size_t buffer_capacity;
    bool in_use;
} log_task_pool_slot_t;

struct log_task_pool {
    log_task_pool_slot_t *slots;
    size_t *free_indices;
    size_t capacity;
    size_t free_count;
    size_t outstanding_count;
    pthread_mutex_t mutex;
    pthread_cond_t available;
};

static size_t find_slot_index(
    const log_task_pool_t *pool,
    const log_task_t *task
)
{
    for (size_t i = 0U; i < pool->capacity; i++) {
        if (&pool->slots[i].task == task) {
            return i;
        }
    }

    return SIZE_MAX;
}

log_task_pool_status_t log_task_pool_create(
    size_t capacity,
    log_task_pool_t **pool_out
)
{
    if (capacity == 0U || pool_out == NULL || *pool_out != NULL) {
        return LOG_TASK_POOL_INVALID_ARGUMENT;
    }

    if (capacity > SIZE_MAX / sizeof(log_task_pool_slot_t) ||
        capacity > SIZE_MAX / sizeof(size_t)) {
        return LOG_TASK_POOL_NO_MEMORY;
    }

    log_task_pool_t *pool = calloc(1U, sizeof(*pool));
    if (pool == NULL) {
        return LOG_TASK_POOL_NO_MEMORY;
    }

    pool->slots = calloc(capacity, sizeof(*pool->slots));
    pool->free_indices = malloc(capacity * sizeof(*pool->free_indices));

    if (pool->slots == NULL || pool->free_indices == NULL) {
        free(pool->free_indices);
        free(pool->slots);
        free(pool);
        return LOG_TASK_POOL_NO_MEMORY;
    }

    if (pthread_mutex_init(&pool->mutex, NULL) != 0) {
        free(pool->free_indices);
        free(pool->slots);
        free(pool);
        return LOG_TASK_POOL_SYNC_ERROR;
    }

    if (pthread_cond_init(&pool->available, NULL) != 0) {
        (void)pthread_mutex_destroy(&pool->mutex);
        free(pool->free_indices);
        free(pool->slots);
        free(pool);
        return LOG_TASK_POOL_SYNC_ERROR;
    }

    pool->capacity = capacity;
    pool->free_count = capacity;
    pool->outstanding_count = 0U;

    for (size_t i = 0U; i < capacity; i++) {
        pool->free_indices[i] = i;
    }

    *pool_out = pool;
    return LOG_TASK_POOL_OK;
}

log_task_pool_status_t log_task_pool_acquire_batch(
    log_task_pool_t *pool,
    size_t max_count,
    log_task_t **tasks_out,
    size_t *acquired_count_out
)
{
    if (acquired_count_out != NULL) {
        *acquired_count_out = 0U;
    }

    if (pool == NULL || max_count == 0U || tasks_out == NULL ||
        acquired_count_out == NULL || max_count > pool->capacity) {
        return LOG_TASK_POOL_INVALID_ARGUMENT;
    }

    for (size_t i = 0U; i < max_count; i++) {
        if (tasks_out[i] != NULL) {
            return LOG_TASK_POOL_INVALID_ARGUMENT;
        }
    }

    if (pthread_mutex_lock(&pool->mutex) != 0) {
        return LOG_TASK_POOL_SYNC_ERROR;
    }

    while (pool->free_count == 0U) {
        if (pthread_cond_wait(&pool->available, &pool->mutex) != 0) {
            (void)pthread_mutex_unlock(&pool->mutex);
            return LOG_TASK_POOL_SYNC_ERROR;
        }
    }

    size_t acquired_count = max_count;
    if (acquired_count > pool->free_count) {
        acquired_count = pool->free_count;
    }

    for (size_t i = 0U; i < acquired_count; i++) {
        size_t slot_index = pool->free_indices[--pool->free_count];
        log_task_pool_slot_t *slot = &pool->slots[slot_index];

        slot->in_use = true;
        slot->task.buffer = slot->buffer;
        slot->task.record = (log_record_t){0};
        slot->task.parsed = false;
        tasks_out[i] = &slot->task;
        pool->outstanding_count++;
    }

    *acquired_count_out = acquired_count;

    if (pthread_mutex_unlock(&pool->mutex) != 0) {
        return LOG_TASK_POOL_SYNC_ERROR;
    }

    return LOG_TASK_POOL_OK;
}

log_task_pool_status_t log_task_pool_set_input(
    log_task_pool_t *pool,
    log_task_t *task,
    const char *input
)
{
    if (pool == NULL || task == NULL || input == NULL) {
        return LOG_TASK_POOL_INVALID_ARGUMENT;
    }

    if (pthread_mutex_lock(&pool->mutex) != 0) {
        return LOG_TASK_POOL_SYNC_ERROR;
    }

    size_t slot_index = find_slot_index(pool, task);
    if (slot_index == SIZE_MAX || !pool->slots[slot_index].in_use ||
        task->buffer != pool->slots[slot_index].buffer) {
        (void)pthread_mutex_unlock(&pool->mutex);
        return LOG_TASK_POOL_INVALID_ARGUMENT;
    }

    log_task_pool_slot_t *slot = &pool->slots[slot_index];

    if (pthread_mutex_unlock(&pool->mutex) != 0) {
        return LOG_TASK_POOL_SYNC_ERROR;
    }

    /* The task owner is exclusive while in_use, so buffer growth needs no
     * pool-wide lock and cannot race with another valid owner operation. */
    size_t input_length = strlen(input);
    if (input_length == SIZE_MAX) {
        return LOG_TASK_POOL_NO_MEMORY;
    }

    size_t required_capacity = input_length + 1U;
    if (required_capacity > slot->buffer_capacity) {
        char *replacement = realloc(slot->buffer, required_capacity);
        if (replacement == NULL) {
            return LOG_TASK_POOL_NO_MEMORY;
        }

        slot->buffer = replacement;
        slot->buffer_capacity = required_capacity;
        task->buffer = replacement;
    }

    memcpy(slot->buffer, input, required_capacity);
    task->buffer = slot->buffer;
    task->record = (log_record_t){0};
    task->parsed = false;

    return LOG_TASK_POOL_OK;
}

log_task_pool_status_t log_task_pool_release_batch(
    log_task_pool_t *pool,
    log_task_t *const *tasks,
    size_t task_count
)
{
    if (pool == NULL || tasks == NULL || task_count == 0U) {
        return LOG_TASK_POOL_INVALID_ARGUMENT;
    }

    if (pthread_mutex_lock(&pool->mutex) != 0) {
        return LOG_TASK_POOL_SYNC_ERROR;
    }

    if (task_count > pool->outstanding_count) {
        (void)pthread_mutex_unlock(&pool->mutex);
        return LOG_TASK_POOL_INVALID_ARGUMENT;
    }

    /* Validate the entire batch first so failures never partially release it. */
    for (size_t i = 0U; i < task_count; i++) {
        if (tasks[i] == NULL) {
            (void)pthread_mutex_unlock(&pool->mutex);
            return LOG_TASK_POOL_INVALID_ARGUMENT;
        }

        size_t slot_index = find_slot_index(pool, tasks[i]);
        if (slot_index == SIZE_MAX || !pool->slots[slot_index].in_use) {
            (void)pthread_mutex_unlock(&pool->mutex);
            return LOG_TASK_POOL_INVALID_ARGUMENT;
        }

        for (size_t j = 0U; j < i; j++) {
            if (tasks[j] == tasks[i]) {
                (void)pthread_mutex_unlock(&pool->mutex);
                return LOG_TASK_POOL_INVALID_ARGUMENT;
            }
        }
    }

    /*
     * Wake waiters before changing ownership. They cannot reacquire the
     * mutex until the complete release transaction below has committed.
     * If broadcast fails, no task has yet returned to the free list.
     */
    if (pthread_cond_broadcast(&pool->available) != 0) {
        if (pthread_mutex_unlock(&pool->mutex) != 0) {
            abort();
        }
        return LOG_TASK_POOL_SYNC_ERROR;
    }

    for (size_t i = 0U; i < task_count; i++) {
        size_t slot_index = find_slot_index(pool, tasks[i]);
        log_task_pool_slot_t *slot = &pool->slots[slot_index];

        slot->task.buffer = slot->buffer;
        slot->task.record = (log_record_t){0};
        slot->task.parsed = false;
        slot->in_use = false;
        pool->free_indices[pool->free_count++] = slot_index;
    }

    pool->outstanding_count -= task_count;

    /* An unlock failure after commit cannot be returned without ambiguity. */
    if (pthread_mutex_unlock(&pool->mutex) != 0) {
        abort();
    }

    return LOG_TASK_POOL_OK;
}

size_t log_task_pool_capacity(const log_task_pool_t *pool)
{
    return pool == NULL ? 0U : pool->capacity;
}

log_task_pool_status_t log_task_pool_destroy(log_task_pool_t *pool)
{
    if (pool == NULL) {
        return LOG_TASK_POOL_INVALID_ARGUMENT;
    }

    if (pthread_mutex_lock(&pool->mutex) != 0) {
        return LOG_TASK_POOL_SYNC_ERROR;
    }

    if (pool->outstanding_count != 0U) {
        (void)pthread_mutex_unlock(&pool->mutex);
        return LOG_TASK_POOL_BUSY;
    }

    if (pthread_mutex_unlock(&pool->mutex) != 0) {
        return LOG_TASK_POOL_SYNC_ERROR;
    }

    int cond_status = pthread_cond_destroy(&pool->available);
    int mutex_status = pthread_mutex_destroy(&pool->mutex);

    for (size_t i = 0U; i < pool->capacity; i++) {
        free(pool->slots[i].buffer);
    }

    free(pool->free_indices);
    free(pool->slots);
    free(pool);

    return (cond_status == 0 && mutex_status == 0)
        ? LOG_TASK_POOL_OK
        : LOG_TASK_POOL_SYNC_ERROR;
}
