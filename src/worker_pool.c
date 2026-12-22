#include "worker_pool.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>

#include "task_queue.h"

typedef enum {
    POOL_STATE_CREATED = 0,
    POOL_STATE_STARTING,
    POOL_STATE_RUNNING,
    POOL_STATE_SHUTTING_DOWN,
    POOL_STATE_STOPPED
} pool_state_t;

typedef struct {
    struct worker_pool *pool;
    size_t worker_id;
    log_task_t **task_batch;
    size_t pending_release_count;
} worker_thread_arg_t;

struct worker_pool {
    size_t worker_count;
    size_t batch_size;
    bool batch_enabled;

    pthread_t *threads;
    worker_thread_arg_t *worker_args;
    bool *thread_joined;
    log_task_t **worker_task_storage;
    size_t threads_created;

    task_queue_t *queue;

    worker_pool_process_fn process_fn;
    worker_pool_release_batch_fn release_batch_fn;
    void *context;

    /* Recovery storage used after workers have joined. */
    log_task_t **shutdown_task_storage;
    size_t shutdown_task_capacity;
    size_t shutdown_pending_count;

    pthread_mutex_t state_mutex;
    pool_state_t state;
    bool start_attempted;

    /* First unexpected queue error reported by any worker. */
    atomic_int worker_error;
};

static worker_pool_status_t map_queue_status(task_queue_status_t status)
{
    switch (status) {
        case TASK_QUEUE_OK:
            return WORKER_POOL_OK;
        case TASK_QUEUE_CLOSED:
            return WORKER_POOL_CLOSED;
        case TASK_QUEUE_NO_MEMORY:
            return WORKER_POOL_NO_MEMORY;
        case TASK_QUEUE_INVALID_ARGUMENT:
        case TASK_QUEUE_OUTPUT_NOT_EMPTY:
            return WORKER_POOL_INVALID_ARGUMENT;
        case TASK_QUEUE_SYNC_ERROR:
            return WORKER_POOL_SYNC_ERROR;
        case TASK_QUEUE_FULL:
        case TASK_QUEUE_EMPTY:
        default:
            return WORKER_POOL_QUEUE_ERROR;
    }
}

static worker_pool_status_t set_pool_state(
    worker_pool_t *pool,
    pool_state_t new_state
)
{
    if (pthread_mutex_lock(&pool->state_mutex) != 0) {
        return WORKER_POOL_SYNC_ERROR;
    }

    pool->state = new_state;

    if (pthread_mutex_unlock(&pool->state_mutex) != 0) {
        return WORKER_POOL_SYNC_ERROR;
    }

    return WORKER_POOL_OK;
}

static void record_worker_error(
    worker_pool_t *pool,
    worker_pool_status_t status
)
{
    int expected = WORKER_POOL_OK;

    (void)atomic_compare_exchange_strong_explicit(
        &pool->worker_error,
        &expected,
        (int)status,
        memory_order_relaxed,
        memory_order_relaxed
    );
}

static void *worker_thread_main(void *argument)
{
    worker_thread_arg_t *worker_arg = argument;
    worker_pool_t *pool = worker_arg->pool;

    for (;;) {
        size_t popped_count = 0U;
        task_queue_status_t queue_status;

        if (pool->batch_enabled) {
            queue_status = task_queue_pop_batch(
                pool->queue,
                worker_arg->task_batch,
                pool->batch_size,
                &popped_count
            );
        } else {
            log_task_t *task = NULL;
            queue_status = task_queue_pop(pool->queue, &task);
            if (queue_status == TASK_QUEUE_OK) {
                worker_arg->task_batch[0] = task;
                popped_count = 1U;
            }
        }

        if (queue_status == TASK_QUEUE_CLOSED) {
            break;
        }

        if (queue_status != TASK_QUEUE_OK) {
            record_worker_error(pool, map_queue_status(queue_status));
            break;
        }

        /* An OK result must transfer at least one task to this worker. */
        if (popped_count == 0U) {
            record_worker_error(pool, WORKER_POOL_QUEUE_ERROR);
            break;
        }

        for (size_t i = 0U; i < popped_count; i++) {
            log_task_t *task = worker_arg->task_batch[i];

            /* The processing callback borrows the task. */
            pool->process_fn(task, worker_arg->worker_id, pool->context);
        }

        if (pool->release_batch_fn != NULL) {
            worker_pool_status_t release_status = pool->release_batch_fn(
                worker_arg->task_batch,
                popped_count,
                pool->context
            );

            if (release_status != WORKER_POOL_OK) {
                /* Keep every pointer for shutdown-time retry. */
                worker_arg->pending_release_count = popped_count;
                break;
            }
        } else {
            for (size_t i = 0U; i < popped_count; i++) {
                destroy_log_task(worker_arg->task_batch[i]);
            }
        }

        for (size_t i = 0U; i < popped_count; i++) {
            worker_arg->task_batch[i] = NULL;
        }
    }

    return NULL;
}

static worker_pool_status_t join_created_threads(worker_pool_t *pool)
{
    worker_pool_status_t result = WORKER_POOL_OK;

    for (size_t i = 0; i < pool->threads_created; ++i) {
        if (pool->thread_joined[i]) {
            continue;
        }

        if (pthread_join(pool->threads[i], NULL) == 0) {
            pool->thread_joined[i] = true;
        } else {
            /* Continue attempting to join the remaining created threads. */
            result = WORKER_POOL_THREAD_ERROR;
        }
    }

    return result;
}

static bool all_created_threads_joined(const worker_pool_t *pool)
{
    for (size_t i = 0; i < pool->threads_created; ++i) {
        if (!pool->thread_joined[i]) {
            return false;
        }
    }

    return true;
}

static worker_pool_status_t worker_pool_create_internal(
    size_t worker_count,
    size_t queue_capacity,
    size_t batch_size,
    bool batch_enabled,
    worker_pool_process_fn process_fn,
    worker_pool_release_batch_fn release_batch_fn,
    void *context,
    worker_pool_t **pool_out
)
{
    if (pool_out == NULL || *pool_out != NULL ||
        worker_count == 0U || queue_capacity == 0U || batch_size == 0U ||
        batch_size > queue_capacity || process_fn == NULL) {
        return WORKER_POOL_INVALID_ARGUMENT;
    }

    if (worker_count > SIZE_MAX / batch_size ||
        (release_batch_fn != NULL &&
         queue_capacity > SIZE_MAX / sizeof(log_task_t *))) {
        return WORKER_POOL_NO_MEMORY;
    }

    size_t task_slot_count = worker_count * batch_size;
    if (task_slot_count > SIZE_MAX / sizeof(log_task_t *)) {
        return WORKER_POOL_NO_MEMORY;
    }

    worker_pool_t *pool = calloc(1U, sizeof(*pool));
    if (pool == NULL) {
        return WORKER_POOL_NO_MEMORY;
    }

    pool->threads = calloc(worker_count, sizeof(*pool->threads));
    pool->worker_args = calloc(worker_count, sizeof(*pool->worker_args));
    pool->thread_joined = calloc(worker_count, sizeof(*pool->thread_joined));
    pool->worker_task_storage = calloc(
        task_slot_count,
        sizeof(*pool->worker_task_storage)
    );
    if (release_batch_fn != NULL) {
        pool->shutdown_task_storage = calloc(
            queue_capacity,
            sizeof(*pool->shutdown_task_storage)
        );
    }

    if (pool->threads == NULL || pool->worker_args == NULL ||
        pool->thread_joined == NULL || pool->worker_task_storage == NULL ||
        (release_batch_fn != NULL && pool->shutdown_task_storage == NULL)) {
        free(pool->shutdown_task_storage);
        free(pool->worker_task_storage);
        free(pool->thread_joined);
        free(pool->worker_args);
        free(pool->threads);
        free(pool);
        return WORKER_POOL_NO_MEMORY;
    }

    if (pthread_mutex_init(&pool->state_mutex, NULL) != 0) {
        free(pool->shutdown_task_storage);
        free(pool->worker_task_storage);
        free(pool->thread_joined);
        free(pool->worker_args);
        free(pool->threads);
        free(pool);
        return WORKER_POOL_SYNC_ERROR;
    }

    task_queue_status_t queue_status = task_queue_create(
        queue_capacity,
        &pool->queue
    );

    if (queue_status != TASK_QUEUE_OK) {
        (void)pthread_mutex_destroy(&pool->state_mutex);
        free(pool->shutdown_task_storage);
        free(pool->worker_task_storage);
        free(pool->thread_joined);
        free(pool->worker_args);
        free(pool->threads);
        free(pool);
        return map_queue_status(queue_status);
    }

    pool->worker_count = worker_count;
    pool->batch_size = batch_size;
    pool->batch_enabled = batch_enabled;
    pool->process_fn = process_fn;
    pool->release_batch_fn = release_batch_fn;
    pool->context = context;
    pool->shutdown_task_capacity =
        release_batch_fn == NULL ? 0U : queue_capacity;
    pool->shutdown_pending_count = 0U;
    pool->state = POOL_STATE_CREATED;
    pool->start_attempted = false;
    pool->threads_created = 0U;
    atomic_init(&pool->worker_error, WORKER_POOL_OK);

    for (size_t i = 0U; i < worker_count; i++) {
        pool->worker_args[i].pool = pool;
        pool->worker_args[i].worker_id = i;
        pool->worker_args[i].task_batch =
            &pool->worker_task_storage[i * batch_size];
    }

    *pool_out = pool;
    return WORKER_POOL_OK;
}

worker_pool_status_t worker_pool_create_with_batch_size(
    size_t worker_count,
    size_t queue_capacity,
    size_t batch_size,
    worker_pool_process_fn process_fn,
    void *context,
    worker_pool_t **pool_out
)
{
    return worker_pool_create_internal(
        worker_count, queue_capacity, batch_size, true,
        process_fn, NULL, context, pool_out
    );
}

worker_pool_status_t worker_pool_create_with_batch_size_and_release(
    size_t worker_count,
    size_t queue_capacity,
    size_t batch_size,
    worker_pool_process_fn process_fn,
    worker_pool_release_batch_fn release_batch_fn,
    void *context,
    worker_pool_t **pool_out
)
{
    if (release_batch_fn == NULL) {
        return WORKER_POOL_INVALID_ARGUMENT;
    }

    return worker_pool_create_internal(
        worker_count, queue_capacity, batch_size, true,
        process_fn, release_batch_fn, context, pool_out
    );
}

worker_pool_status_t worker_pool_create_with_release(
    size_t worker_count,
    size_t queue_capacity,
    worker_pool_process_fn process_fn,
    worker_pool_release_batch_fn release_batch_fn,
    void *context,
    worker_pool_t **pool_out
)
{
    if (release_batch_fn == NULL) {
        return WORKER_POOL_INVALID_ARGUMENT;
    }

    return worker_pool_create_internal(
        worker_count, queue_capacity, 1U, false,
        process_fn, release_batch_fn, context, pool_out
    );
}

worker_pool_status_t worker_pool_create(
    size_t worker_count,
    size_t queue_capacity,
    worker_pool_process_fn process_fn,
    void *context,
    worker_pool_t **pool_out
)
{
    return worker_pool_create_internal(
        worker_count, queue_capacity, 1U, false,
        process_fn, NULL, context, pool_out
    );
}

worker_pool_status_t worker_pool_start(worker_pool_t *pool)
{
    if (pool == NULL) {
        return WORKER_POOL_INVALID_ARGUMENT;
    }

    if (pthread_mutex_lock(&pool->state_mutex) != 0) {
        return WORKER_POOL_SYNC_ERROR;
    }

    if (pool->state != POOL_STATE_CREATED || pool->start_attempted) {
        (void)pthread_mutex_unlock(&pool->state_mutex);
        return WORKER_POOL_ALREADY_STARTED;
    }

    pool->start_attempted = true;
    pool->state = POOL_STATE_STARTING;

    if (pthread_mutex_unlock(&pool->state_mutex) != 0) {
        return WORKER_POOL_SYNC_ERROR;
    }

    for (size_t i = 0; i < pool->worker_count; ++i) {
        int thread_result = pthread_create(
            &pool->threads[i],
            NULL,
            worker_thread_main,
            &pool->worker_args[i]
        );

        if (thread_result != 0) {
            /*
             * Prevent submissions, close the queue to wake existing workers,
             * then join every thread that was created successfully.
             */
            worker_pool_status_t state_status = set_pool_state(
                pool,
                POOL_STATE_SHUTTING_DOWN
            );
            if (state_status != WORKER_POOL_OK) {
                return state_status;
            }

            task_queue_status_t close_status = task_queue_close(pool->queue);
            if (close_status != TASK_QUEUE_OK) {
                return map_queue_status(close_status);
            }

            worker_pool_status_t join_status = join_created_threads(pool);
            if (join_status != WORKER_POOL_OK ||
                !all_created_threads_joined(pool)) {
                return WORKER_POOL_THREAD_ERROR;
            }

            state_status = set_pool_state(pool, POOL_STATE_STOPPED);
            if (state_status != WORKER_POOL_OK) {
                return state_status;
            }

            return WORKER_POOL_THREAD_ERROR;
        }

        ++pool->threads_created;
    }

    return set_pool_state(pool, POOL_STATE_RUNNING);
}

worker_pool_status_t worker_pool_submit_batch(
    worker_pool_t *pool,
    log_task_t *const *tasks,
    size_t task_count,
    size_t *submitted_count_out
)
{
    if (submitted_count_out == NULL) {
        return WORKER_POOL_INVALID_ARGUMENT;
    }

    *submitted_count_out = 0U;

    if (pool == NULL || tasks == NULL || task_count == 0U) {
        return WORKER_POOL_INVALID_ARGUMENT;
    }

    /* Validate all pointers before the queue can take ownership of any task. */
    for (size_t i = 0U; i < task_count; i++) {
        if (tasks[i] == NULL) {
            return WORKER_POOL_INVALID_ARGUMENT;
        }
    }

    if (pthread_mutex_lock(&pool->state_mutex) != 0) {
        return WORKER_POOL_SYNC_ERROR;
    }

    pool_state_t state = pool->state;

    if (pthread_mutex_unlock(&pool->state_mutex) != 0) {
        return WORKER_POOL_SYNC_ERROR;
    }

    if (state == POOL_STATE_CREATED || state == POOL_STATE_STARTING) {
        return WORKER_POOL_NOT_STARTED;
    }

    if (state != POOL_STATE_RUNNING) {
        return WORKER_POOL_CLOSED;
    }

    return map_queue_status(task_queue_push_batch(
        pool->queue,
        tasks,
        task_count,
        submitted_count_out
    ));
}

worker_pool_status_t worker_pool_submit(
    worker_pool_t *pool,
    log_task_t *task
)
{
    if (pool == NULL || task == NULL) {
        return WORKER_POOL_INVALID_ARGUMENT;
    }

    if (pthread_mutex_lock(&pool->state_mutex) != 0) {
        return WORKER_POOL_SYNC_ERROR;
    }

    pool_state_t state = pool->state;

    if (pthread_mutex_unlock(&pool->state_mutex) != 0) {
        return WORKER_POOL_SYNC_ERROR;
    }

    if (state == POOL_STATE_CREATED || state == POOL_STATE_STARTING) {
        return WORKER_POOL_NOT_STARTED;
    }

    if (state != POOL_STATE_RUNNING) {
        return WORKER_POOL_CLOSED;
    }

    return map_queue_status(task_queue_push(pool->queue, task));
}

static worker_pool_status_t release_pending_custom_tasks(worker_pool_t *pool)
{
    if (pool->release_batch_fn == NULL) {
        return WORKER_POOL_OK;
    }

    /* First retry batches retained by workers whose release callback failed. */
    for (size_t i = 0U; i < pool->threads_created; i++) {
        worker_thread_arg_t *worker_arg = &pool->worker_args[i];
        size_t pending_count = worker_arg->pending_release_count;

        if (pending_count == 0U) {
            continue;
        }

        worker_pool_status_t status = pool->release_batch_fn(
            worker_arg->task_batch,
            pending_count,
            pool->context
        );
        if (status != WORKER_POOL_OK) {
            return status;
        }

        for (size_t j = 0U; j < pending_count; j++) {
            worker_arg->task_batch[j] = NULL;
        }
        worker_arg->pending_release_count = 0U;
    }

    /* Then retry a batch retained by an earlier shutdown-time drain. */
    if (pool->shutdown_pending_count > 0U) {
        worker_pool_status_t status = pool->release_batch_fn(
            pool->shutdown_task_storage,
            pool->shutdown_pending_count,
            pool->context
        );
        if (status != WORKER_POOL_OK) {
            return status;
        }

        for (size_t i = 0U; i < pool->shutdown_pending_count; i++) {
            pool->shutdown_task_storage[i] = NULL;
        }
        pool->shutdown_pending_count = 0U;
    }

    /*
     * If a worker exited because of an internal queue error, accepted tasks
     * may remain in the closed queue. Transfer them to the custom releaser
     * before queue destruction can apply the legacy destroy_log_task path.
     */
    for (;;) {
        size_t popped_count = 0U;
        task_queue_status_t queue_status = task_queue_pop_batch(
            pool->queue,
            pool->shutdown_task_storage,
            pool->shutdown_task_capacity,
            &popped_count
        );

        if (queue_status == TASK_QUEUE_CLOSED) {
            return WORKER_POOL_OK;
        }
        if (queue_status != TASK_QUEUE_OK) {
            return map_queue_status(queue_status);
        }
        if (popped_count == 0U) {
            return WORKER_POOL_QUEUE_ERROR;
        }

        worker_pool_status_t release_status = pool->release_batch_fn(
            pool->shutdown_task_storage,
            popped_count,
            pool->context
        );
        if (release_status != WORKER_POOL_OK) {
            pool->shutdown_pending_count = popped_count;
            return release_status;
        }

        for (size_t i = 0U; i < popped_count; i++) {
            pool->shutdown_task_storage[i] = NULL;
        }
    }
}

static bool has_pending_custom_tasks(const worker_pool_t *pool)
{
    if (pool->shutdown_pending_count > 0U) {
        return true;
    }

    for (size_t i = 0U; i < pool->threads_created; i++) {
        if (pool->worker_args[i].pending_release_count > 0U) {
            return true;
        }
    }

    return false;
}

worker_pool_status_t worker_pool_shutdown(worker_pool_t *pool)
{
    if (pool == NULL) {
        return WORKER_POOL_INVALID_ARGUMENT;
    }

    if (pthread_mutex_lock(&pool->state_mutex) != 0) {
        return WORKER_POOL_SYNC_ERROR;
    }

    if (pool->state == POOL_STATE_STOPPED) {
        (void)pthread_mutex_unlock(&pool->state_mutex);

        worker_pool_status_t release_status =
            release_pending_custom_tasks(pool);
        if (release_status != WORKER_POOL_OK) {
            return release_status;
        }

        return (worker_pool_status_t)atomic_load_explicit(
            &pool->worker_error,
            memory_order_relaxed
        );
    }

    /* Lifecycle operations (start/shutdown/destroy) must be externally serialized. */
    pool->state = POOL_STATE_SHUTTING_DOWN;

    if (pthread_mutex_unlock(&pool->state_mutex) != 0) {
        return WORKER_POOL_SYNC_ERROR;
    }

    task_queue_status_t close_status = task_queue_close(pool->queue);
    if (close_status != TASK_QUEUE_OK) {
        return map_queue_status(close_status);
    }

    worker_pool_status_t join_status = join_created_threads(pool);
    if (join_status != WORKER_POOL_OK ||
        !all_created_threads_joined(pool)) {
        return WORKER_POOL_THREAD_ERROR;
    }

    worker_pool_status_t state_status = set_pool_state(
        pool,
        POOL_STATE_STOPPED
    );
    if (state_status != WORKER_POOL_OK) {
        return state_status;
    }

    worker_pool_status_t release_status =
        release_pending_custom_tasks(pool);
    if (release_status != WORKER_POOL_OK) {
        return release_status;
    }

    return (worker_pool_status_t)atomic_load_explicit(
        &pool->worker_error,
        memory_order_relaxed
    );
}

worker_pool_status_t worker_pool_destroy(worker_pool_t *pool)
{
    if (pool == NULL) {
        return WORKER_POOL_INVALID_ARGUMENT;
    }

    if (pthread_mutex_lock(&pool->state_mutex) != 0) {
        return WORKER_POOL_SYNC_ERROR;
    }

    bool may_destroy = pool->state == POOL_STATE_CREATED ||
                       pool->state == POOL_STATE_STOPPED;

    if (pthread_mutex_unlock(&pool->state_mutex) != 0) {
        return WORKER_POOL_SYNC_ERROR;
    }

    if (!may_destroy) {
        return WORKER_POOL_NOT_SHUTDOWN;
    }

    if (pool->release_batch_fn != NULL) {
        size_t queued_count = 0U;
        if (has_pending_custom_tasks(pool)) {
            return WORKER_POOL_NOT_SHUTDOWN;
        }

        task_queue_status_t size_status = task_queue_size(
            pool->queue,
            &queued_count
        );
        if (size_status != TASK_QUEUE_OK) {
            return map_queue_status(size_status);
        }
        if (queued_count != 0U) {
            return WORKER_POOL_NOT_SHUTDOWN;
        }
    }

    /* The queue API requires closure before destruction. */
    if (pool->queue != NULL) {
        task_queue_status_t close_status = task_queue_close(pool->queue);
        if (close_status != TASK_QUEUE_OK) {
            return map_queue_status(close_status);
        }

        task_queue_status_t queue_status = task_queue_destroy(pool->queue);
        if (queue_status != TASK_QUEUE_OK) {
            return map_queue_status(queue_status);
        }
    }

    if (pthread_mutex_destroy(&pool->state_mutex) != 0) {
        return WORKER_POOL_SYNC_ERROR;
    }

    free(pool->shutdown_task_storage);
    free(pool->worker_task_storage);
    free(pool->thread_joined);
    free(pool->worker_args);
    free(pool->threads);
    free(pool);

    return WORKER_POOL_OK;
}
