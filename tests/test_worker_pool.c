#include "worker_pool.h"

#include <assert.h>
#include <errno.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#define TEST_WORKER_COUNT 4
#define TEST_TASK_COUNT 12
#define CALLBACK_TIMEOUT_SECONDS 5

typedef struct {
    pthread_mutex_t mutex;
    pthread_cond_t condition;

    size_t processed;
    size_t active_callbacks;
    size_t max_active_callbacks;
    size_t worker_invocations[TEST_WORKER_COUNT];

    bool wait_for_all_workers;
    bool release_callbacks;
    bool barrier_reached;
    bool barrier_timed_out;
    bool invalid_worker_id;
    bool synchronization_error;
} test_context_t;

/*
 * The worker-pool tests do not inspect parsed log fields. Construct a minimal
 * owned task so these tests focus on pool scheduling and task ownership rather
 * than duplicating parser tests already covered by M1.
 */
static log_task_t *make_test_task(void)
{
    log_task_t *task = calloc(1, sizeof(*task));
    if (task == NULL) {
        return NULL;
    }

    task->buffer = malloc(1);
    if (task->buffer == NULL) {
        free(task);
        return NULL;
    }

    task->buffer[0] = '\0';
    return task;
}

static void context_init(test_context_t *context, bool wait_for_all_workers)
{
    *context = (test_context_t){0};
    context->wait_for_all_workers = wait_for_all_workers;

    assert(pthread_mutex_init(&context->mutex, NULL) == 0);
    assert(pthread_cond_init(&context->condition, NULL) == 0);
}

static void context_destroy(test_context_t *context)
{
    assert(pthread_cond_destroy(&context->condition) == 0);
    assert(pthread_mutex_destroy(&context->mutex) == 0);
}

static struct timespec deadline_after_seconds(time_t seconds)
{
    struct timespec deadline;

    assert(clock_gettime(CLOCK_REALTIME, &deadline) == 0);
    deadline.tv_sec += seconds;
    return deadline;
}

static void process_test_task(
    log_task_t *task,
    size_t worker_id,
    void *opaque_context
)
{
    test_context_t *context = opaque_context;
    const struct timespec deadline =
        deadline_after_seconds(CALLBACK_TIMEOUT_SECONDS);

    assert(task != NULL);
    assert(task->buffer != NULL);
    assert(pthread_mutex_lock(&context->mutex) == 0);

    ++context->processed;

    if (worker_id >= TEST_WORKER_COUNT) {
        context->invalid_worker_id = true;
    } else {
        ++context->worker_invocations[worker_id];
    }

    ++context->active_callbacks;
    if (context->active_callbacks > context->max_active_callbacks) {
        context->max_active_callbacks = context->active_callbacks;
    }

    if (context->wait_for_all_workers && !context->release_callbacks) {
        if (context->active_callbacks == TEST_WORKER_COUNT) {
            context->barrier_reached = true;
            context->release_callbacks = true;
            assert(pthread_cond_broadcast(&context->condition) == 0);
        }

        while (!context->release_callbacks) {
            int wait_status = pthread_cond_timedwait(
                &context->condition,
                &context->mutex,
                &deadline
            );

            if (wait_status == ETIMEDOUT) {
                context->barrier_timed_out = true;
                context->release_callbacks = true;
                assert(pthread_cond_broadcast(&context->condition) == 0);
                break;
            }

            if (wait_status != 0) {
                context->synchronization_error = true;
                context->release_callbacks = true;
                assert(pthread_cond_broadcast(&context->condition) == 0);
                break;
            }
        }
    }

    --context->active_callbacks;
    assert(pthread_cond_broadcast(&context->condition) == 0);
    assert(pthread_mutex_unlock(&context->mutex) == 0);
}

static void test_invalid_arguments_and_unstarted_pool(void)
{
    test_context_t context;
    worker_pool_t *pool = NULL;
    worker_pool_t *unexpected_pool = (worker_pool_t *)1;
    log_task_t *task;

    context_init(&context, false);

    assert(worker_pool_create(
        0, 1, process_test_task, &context, &pool
    ) == WORKER_POOL_INVALID_ARGUMENT);
    assert(pool == NULL);

    assert(worker_pool_create(
        1, 0, process_test_task, &context, &pool
    ) == WORKER_POOL_INVALID_ARGUMENT);
    assert(pool == NULL);

    assert(worker_pool_create(
        1, 1, NULL, &context, &pool
    ) == WORKER_POOL_INVALID_ARGUMENT);
    assert(pool == NULL);

    assert(worker_pool_create(
        1, 1, process_test_task, &context, NULL
    ) == WORKER_POOL_INVALID_ARGUMENT);

    assert(worker_pool_create(
        1, 1, process_test_task, &context, &unexpected_pool
    ) == WORKER_POOL_INVALID_ARGUMENT);
    assert(unexpected_pool == (worker_pool_t *)1);

    assert(worker_pool_start(NULL) == WORKER_POOL_INVALID_ARGUMENT);
    assert(worker_pool_submit(NULL, NULL) == WORKER_POOL_INVALID_ARGUMENT);
    assert(worker_pool_shutdown(NULL) == WORKER_POOL_INVALID_ARGUMENT);
    assert(worker_pool_destroy(NULL) == WORKER_POOL_INVALID_ARGUMENT);

    assert(worker_pool_create(
        2, 2, process_test_task, &context, &pool
    ) == WORKER_POOL_OK);

    task = make_test_task();
    assert(task != NULL);
    assert(worker_pool_submit(pool, task) == WORKER_POOL_NOT_STARTED);

    /* Failed submission leaves task ownership with this test. */
    destroy_log_task(task);

    assert(worker_pool_destroy(pool) == WORKER_POOL_OK);
    context_destroy(&context);

    puts("[PASS] Invalid arguments and unstarted-pool ownership");
}

static void test_workers_process_tasks_and_shutdown_drains_queue(void)
{
    test_context_t context;
    worker_pool_t *pool = NULL;

    context_init(&context, true);

    assert(worker_pool_create(
        TEST_WORKER_COUNT,
        TEST_TASK_COUNT,
        process_test_task,
        &context,
        &pool
    ) == WORKER_POOL_OK);

    assert(worker_pool_start(pool) == WORKER_POOL_OK);
    assert(worker_pool_start(pool) == WORKER_POOL_ALREADY_STARTED);

    for (size_t i = 0; i < TEST_TASK_COUNT; ++i) {
        log_task_t *task = make_test_task();
        assert(task != NULL);
        assert(worker_pool_submit(pool, task) == WORKER_POOL_OK);
        /* Ownership transferred: do not access task after this point. */
    }

    assert(worker_pool_destroy(pool) == WORKER_POOL_NOT_SHUTDOWN);

    /* Shutdown must drain accepted tasks before joining the workers. */
    assert(worker_pool_shutdown(pool) == WORKER_POOL_OK);
    assert(worker_pool_shutdown(pool) == WORKER_POOL_OK);
    assert(worker_pool_start(pool) == WORKER_POOL_ALREADY_STARTED);

    assert(pthread_mutex_lock(&context.mutex) == 0);
    assert(context.processed == TEST_TASK_COUNT);
    assert(context.active_callbacks == 0);
    assert(context.max_active_callbacks == TEST_WORKER_COUNT);
    assert(context.barrier_reached);
    assert(!context.barrier_timed_out);
    assert(!context.invalid_worker_id);
    assert(!context.synchronization_error);

    for (size_t i = 0; i < TEST_WORKER_COUNT; ++i) {
        assert(context.worker_invocations[i] > 0);
    }
    assert(pthread_mutex_unlock(&context.mutex) == 0);

    /* A rejected post-shutdown submission remains caller-owned. */
    log_task_t *late_task = make_test_task();
    assert(late_task != NULL);
    assert(worker_pool_submit(pool, late_task) == WORKER_POOL_CLOSED);
    destroy_log_task(late_task);

    assert(worker_pool_destroy(pool) == WORKER_POOL_OK);
    context_destroy(&context);

    puts("[PASS] Multiworker processing, worker IDs and graceful queue drain");
}

static void test_idle_shutdown_and_never_started_shutdown(void)
{
    test_context_t context;
    worker_pool_t *pool = NULL;

    context_init(&context, false);

    /* Idle workers must wake when shutdown closes the empty queue. */
    assert(worker_pool_create(
        3, 1, process_test_task, &context, &pool
    ) == WORKER_POOL_OK);
    assert(worker_pool_start(pool) == WORKER_POOL_OK);
    assert(worker_pool_shutdown(pool) == WORKER_POOL_OK);

    assert(pthread_mutex_lock(&context.mutex) == 0);
    assert(context.processed == 0);
    assert(pthread_mutex_unlock(&context.mutex) == 0);
    assert(worker_pool_destroy(pool) == WORKER_POOL_OK);

    /* A pool that was never started can also be shut down and destroyed. */
    pool = NULL;
    assert(worker_pool_create(
        2, 2, process_test_task, &context, &pool
    ) == WORKER_POOL_OK);
    assert(worker_pool_shutdown(pool) == WORKER_POOL_OK);
    assert(worker_pool_destroy(pool) == WORKER_POOL_OK);

    context_destroy(&context);
    puts("[PASS] Idle-worker shutdown and never-started shutdown");
}

int main(void)
{
    test_invalid_arguments_and_unstarted_pool();
    test_workers_process_tasks_and_shutdown_drains_queue();
    test_idle_shutdown_and_never_started_shutdown();

    puts("\nAll worker-pool tests passed.");
    return EXIT_SUCCESS;
}
