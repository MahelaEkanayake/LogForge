#define _POSIX_C_SOURCE 200809L

#include "worker_pool.h"

#include <assert.h>
#include <errno.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#define PARTIAL_QUEUE_CAPACITY 2U
#define PARTIAL_BATCH_SIZE 2U
#define CONCURRENT_WORKER_COUNT 3U
#define CONCURRENT_QUEUE_CAPACITY 12U
#define CONCURRENT_BATCH_SIZE 4U
#define CONCURRENT_TASK_COUNT 12U
#define TEST_TIMEOUT_SECONDS 5

typedef struct {
    pthread_mutex_t mutex;
    pthread_cond_t condition;
    bool first_callback_entered;
    bool release_first_callback;
    size_t processed;
    size_t seen[5];
    size_t worker_calls[1];
} partial_context_t;

typedef struct {
    pthread_mutex_t mutex;
    pthread_cond_t condition;
    bool worker_seen[CONCURRENT_WORKER_COUNT];
    size_t worker_calls[CONCURRENT_WORKER_COUNT];
    size_t workers_at_barrier;
    size_t processed;
    bool barrier_reached;
    bool barrier_timed_out;
} concurrent_context_t;

static log_task_t *make_task(char identifier)
{
    log_task_t *task = calloc(1U, sizeof(*task));
    if (task == NULL) {
        return NULL;
    }

    task->buffer = malloc(2U);
    if (task->buffer == NULL) {
        free(task);
        return NULL;
    }

    task->buffer[0] = identifier;
    task->buffer[1] = '\0';
    return task;
}

static struct timespec deadline_after_seconds(time_t seconds)
{
    struct timespec deadline;

    assert(clock_gettime(CLOCK_REALTIME, &deadline) == 0);
    deadline.tv_sec += seconds;
    return deadline;
}

static void partial_context_init(partial_context_t *context)
{
    *context = (partial_context_t){0};
    assert(pthread_mutex_init(&context->mutex, NULL) == 0);
    assert(pthread_cond_init(&context->condition, NULL) == 0);
}

static void partial_context_destroy(partial_context_t *context)
{
    assert(pthread_cond_destroy(&context->condition) == 0);
    assert(pthread_mutex_destroy(&context->mutex) == 0);
}

static void partial_callback(
    log_task_t *task,
    size_t worker_id,
    void *opaque_context
)
{
    partial_context_t *context = opaque_context;
    unsigned char identifier = (unsigned char)task->buffer[0];
    size_t identifier_index;

    assert(worker_id == 0U);
    assert(identifier >= (unsigned char)'0');
    assert(identifier <= (unsigned char)'4');
    identifier_index = (size_t)(identifier - (unsigned char)'0');
    assert(pthread_mutex_lock(&context->mutex) == 0);

    ++context->processed;
    ++context->seen[identifier_index];
    ++context->worker_calls[worker_id];

    if (identifier == (unsigned char)'0') {
        context->first_callback_entered = true;
        assert(pthread_cond_broadcast(&context->condition) == 0);

        while (!context->release_first_callback) {
            assert(pthread_cond_wait(
                &context->condition,
                &context->mutex
            ) == 0);
        }
    }

    assert(pthread_mutex_unlock(&context->mutex) == 0);
}

static void wait_for_first_callback(partial_context_t *context)
{
    const struct timespec deadline =
        deadline_after_seconds(TEST_TIMEOUT_SECONDS);

    assert(pthread_mutex_lock(&context->mutex) == 0);
    while (!context->first_callback_entered) {
        int status = pthread_cond_timedwait(
            &context->condition,
            &context->mutex,
            &deadline
        );
        assert(status == 0);
    }
    assert(pthread_mutex_unlock(&context->mutex) == 0);
}

static void test_partial_batch_submission_and_ownership(void)
{
    partial_context_t context;
    worker_pool_t *pool = NULL;
    size_t submitted = 99U;

    partial_context_init(&context);

    assert(worker_pool_create_with_batch_size(
        1U,
        PARTIAL_QUEUE_CAPACITY,
        0U,
        partial_callback,
        &context,
        &pool
    ) == WORKER_POOL_INVALID_ARGUMENT);
    assert(pool == NULL);

    assert(worker_pool_create_with_batch_size(
        1U,
        PARTIAL_QUEUE_CAPACITY,
        PARTIAL_QUEUE_CAPACITY + 1U,
        partial_callback,
        &context,
        &pool
    ) == WORKER_POOL_INVALID_ARGUMENT);
    assert(pool == NULL);

    assert(worker_pool_create_with_batch_size(
        1U,
        PARTIAL_QUEUE_CAPACITY,
        PARTIAL_BATCH_SIZE,
        partial_callback,
        &context,
        &pool
    ) == WORKER_POOL_OK);

    log_task_t *before_start = make_task('9');
    assert(before_start != NULL);
    assert(worker_pool_submit_batch(
        pool,
        &before_start,
        1U,
        &submitted
    ) == WORKER_POOL_NOT_STARTED);
    assert(submitted == 0U);
    destroy_log_task(before_start);

    log_task_t *invalid_batch[2] = {make_task('8'), NULL};
    assert(invalid_batch[0] != NULL);
    submitted = 99U;
    assert(worker_pool_submit_batch(
        pool,
        invalid_batch,
        2U,
        &submitted
    ) == WORKER_POOL_INVALID_ARGUMENT);
    assert(submitted == 0U);
    destroy_log_task(invalid_batch[0]);

    assert(worker_pool_submit_batch(
        pool,
        NULL,
        1U,
        &submitted
    ) == WORKER_POOL_INVALID_ARGUMENT);
    assert(worker_pool_submit_batch(
        pool,
        NULL,
        0U,
        &submitted
    ) == WORKER_POOL_INVALID_ARGUMENT);
    assert(worker_pool_submit_batch(
        pool,
        NULL,
        1U,
        NULL
    ) == WORKER_POOL_INVALID_ARGUMENT);

    assert(worker_pool_start(pool) == WORKER_POOL_OK);

    /* Hold the only worker so the queue remains empty and deterministic. */
    log_task_t *first_task = make_task('0');
    assert(first_task != NULL);
    assert(worker_pool_submit(pool, first_task) == WORKER_POOL_OK);
    wait_for_first_callback(&context);

    /* Queue capacity is two, so this four-task submission accepts two. */
    log_task_t *batch[4] = {
        make_task('1'),
        make_task('2'),
        make_task('3'),
        make_task('4')
    };
    for (size_t i = 0U; i < 4U; i++) {
        assert(batch[i] != NULL);
    }

    submitted = 0U;
    assert(worker_pool_submit_batch(
        pool,
        batch,
        4U,
        &submitted
    ) == WORKER_POOL_OK);
    assert(submitted == PARTIAL_QUEUE_CAPACITY);

    /* The first two tasks transferred; the remaining two are still ours. */
    destroy_log_task(batch[2]);
    destroy_log_task(batch[3]);

    assert(pthread_mutex_lock(&context.mutex) == 0);
    context.release_first_callback = true;
    assert(pthread_cond_broadcast(&context.condition) == 0);
    assert(pthread_mutex_unlock(&context.mutex) == 0);

    assert(worker_pool_shutdown(pool) == WORKER_POOL_OK);

    assert(context.processed == 3U);
    assert(context.seen[0] == 1U);
    assert(context.seen[1] == 1U);
    assert(context.seen[2] == 1U);
    assert(context.seen[3] == 0U);
    assert(context.seen[4] == 0U);

    /* After shutdown no tasks transfer to the pool. */
    log_task_t *late_batch[2] = {make_task('5'), make_task('6')};
    assert(late_batch[0] != NULL && late_batch[1] != NULL);
    submitted = 99U;
    assert(worker_pool_submit_batch(
        pool,
        late_batch,
        2U,
        &submitted
    ) == WORKER_POOL_CLOSED);
    assert(submitted == 0U);
    destroy_log_task(late_batch[0]);
    destroy_log_task(late_batch[1]);

    assert(worker_pool_destroy(pool) == WORKER_POOL_OK);
    partial_context_destroy(&context);

    puts("[PASS] Batch submission partial progress and task ownership");
}

static void concurrent_context_init(concurrent_context_t *context)
{
    *context = (concurrent_context_t){0};
    assert(pthread_mutex_init(&context->mutex, NULL) == 0);
    assert(pthread_cond_init(&context->condition, NULL) == 0);
}

static void concurrent_context_destroy(concurrent_context_t *context)
{
    assert(pthread_cond_destroy(&context->condition) == 0);
    assert(pthread_mutex_destroy(&context->mutex) == 0);
}

static void concurrent_callback(
    log_task_t *task,
    size_t worker_id,
    void *opaque_context
)
{
    concurrent_context_t *context = opaque_context;
    const struct timespec deadline =
        deadline_after_seconds(TEST_TIMEOUT_SECONDS);

    assert(task != NULL);
    assert(worker_id < CONCURRENT_WORKER_COUNT);
    assert(pthread_mutex_lock(&context->mutex) == 0);

    ++context->processed;
    ++context->worker_calls[worker_id];

    if (!context->worker_seen[worker_id]) {
        context->worker_seen[worker_id] = true;
        ++context->workers_at_barrier;

        if (context->workers_at_barrier == CONCURRENT_WORKER_COUNT) {
            context->barrier_reached = true;
            assert(pthread_cond_broadcast(&context->condition) == 0);
        }

        while (!context->barrier_reached) {
            int status = pthread_cond_timedwait(
                &context->condition,
                &context->mutex,
                &deadline
            );

            if (status == ETIMEDOUT) {
                context->barrier_timed_out = true;
                context->barrier_reached = true;
                assert(pthread_cond_broadcast(&context->condition) == 0);
                break;
            }

            assert(status == 0);
        }
    }

    assert(pthread_mutex_unlock(&context->mutex) == 0);
}

static void test_batch_workers_run_concurrently_and_drain_on_shutdown(void)
{
    concurrent_context_t context;
    worker_pool_t *pool = NULL;
    log_task_t *batch[CONCURRENT_TASK_COUNT];
    size_t submitted = 0U;

    concurrent_context_init(&context);

    assert(worker_pool_create_with_batch_size(
        CONCURRENT_WORKER_COUNT,
        CONCURRENT_QUEUE_CAPACITY,
        CONCURRENT_BATCH_SIZE,
        concurrent_callback,
        &context,
        &pool
    ) == WORKER_POOL_OK);
    assert(worker_pool_start(pool) == WORKER_POOL_OK);

    for (size_t i = 0U; i < CONCURRENT_TASK_COUNT; i++) {
        batch[i] = make_task('x');
        assert(batch[i] != NULL);
    }

    assert(worker_pool_submit_batch(
        pool,
        batch,
        CONCURRENT_TASK_COUNT,
        &submitted
    ) == WORKER_POOL_OK);
    assert(submitted == CONCURRENT_TASK_COUNT);

    /* All submitted pointers are now pool-owned. */
    assert(worker_pool_shutdown(pool) == WORKER_POOL_OK);

    assert(context.processed == CONCURRENT_TASK_COUNT);
    assert(context.barrier_reached);
    assert(!context.barrier_timed_out);

    for (size_t i = 0U; i < CONCURRENT_WORKER_COUNT; i++) {
        assert(context.worker_seen[i]);
        assert(context.worker_calls[i] > 0U);
    }

    assert(worker_pool_destroy(pool) == WORKER_POOL_OK);
    concurrent_context_destroy(&context);

    puts("[PASS] Batch workers execute concurrently and drain accepted work");
}

int main(void)
{
    test_partial_batch_submission_and_ownership();
    test_batch_workers_run_concurrently_and_drain_on_shutdown();

    puts("\nAll batch worker-pool tests passed.");
    return EXIT_SUCCESS;
}
