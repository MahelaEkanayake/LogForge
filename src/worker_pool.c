#include "worker_pool.h"

#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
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
} worker_thread_arg_t;

struct worker_pool {
    size_t worker_count;

    pthread_t *threads;
    worker_thread_arg_t *worker_args;
    bool *thread_joined;
    size_t threads_created;

    task_queue_t *queue;

    worker_pool_process_fn process_fn;
    void *context;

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
    const worker_thread_arg_t *worker_arg = argument;
    worker_pool_t *pool = worker_arg->pool;

    for (;;) {
        log_task_t *task = NULL;
        task_queue_status_t queue_status = task_queue_pop(
            pool->queue,
            &task
        );

        if (queue_status == TASK_QUEUE_CLOSED) {
            break;
        }

        if (queue_status != TASK_QUEUE_OK) {
            record_worker_error(pool, map_queue_status(queue_status));
            break;
        }

        /* The callback borrows the task; the worker remains its owner. */
        pool->process_fn(task, worker_arg->worker_id, pool->context);
        destroy_log_task(task);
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

worker_pool_status_t worker_pool_create(
    size_t worker_count,
    size_t queue_capacity,
    worker_pool_process_fn process_fn,
    void *context,
    worker_pool_t **pool_out
)
{
    if (pool_out == NULL || *pool_out != NULL ||
        worker_count == 0 || queue_capacity == 0 || process_fn == NULL) {
        return WORKER_POOL_INVALID_ARGUMENT;
    }

    worker_pool_t *pool = calloc(1, sizeof(*pool));
    if (pool == NULL) {
        return WORKER_POOL_NO_MEMORY;
    }

    pool->threads = calloc(worker_count, sizeof(*pool->threads));
    pool->worker_args = calloc(worker_count, sizeof(*pool->worker_args));
    pool->thread_joined = calloc(worker_count, sizeof(*pool->thread_joined));

    if (pool->threads == NULL || pool->worker_args == NULL ||
        pool->thread_joined == NULL) {
        free(pool->thread_joined);
        free(pool->worker_args);
        free(pool->threads);
        free(pool);
        return WORKER_POOL_NO_MEMORY;
    }

    if (pthread_mutex_init(&pool->state_mutex, NULL) != 0) {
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
        free(pool->thread_joined);
        free(pool->worker_args);
        free(pool->threads);
        free(pool);
        return map_queue_status(queue_status);
    }

    pool->worker_count = worker_count;
    pool->process_fn = process_fn;
    pool->context = context;
    pool->state = POOL_STATE_CREATED;
    pool->start_attempted = false;
    pool->threads_created = 0;
    atomic_init(&pool->worker_error, WORKER_POOL_OK);

    for (size_t i = 0; i < worker_count; ++i) {
        pool->worker_args[i].pool = pool;
        pool->worker_args[i].worker_id = i;
    }

    *pool_out = pool;
    return WORKER_POOL_OK;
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

    /* The queue API requires closure before destruction. */
    if (pool->queue != NULL) {
        task_queue_status_t close_status = task_queue_close(pool->queue);
        if (close_status != TASK_QUEUE_OK) {
            return map_queue_status(close_status);
        }

        task_queue_status_t destroy_status = task_queue_destroy(pool->queue);
        if (destroy_status != TASK_QUEUE_OK) {
            return map_queue_status(destroy_status);
        }

        /* Keep destruction retryable if mutex destruction unexpectedly fails. */
        pool->queue = NULL;
    }

    if (pthread_mutex_destroy(&pool->state_mutex) != 0) {
        return WORKER_POOL_SYNC_ERROR;
    }

    free(pool->thread_joined);
    free(pool->worker_args);
    free(pool->threads);
    free(pool);

    return WORKER_POOL_OK;
}
