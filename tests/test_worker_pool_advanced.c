#define _POSIX_C_SOURCE 200809L

#include "worker_pool.h"

#include <assert.h>
#include <errno.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

#define TEST_TIMEOUT_SECONDS 5

/*
 * Link this test with GNU ld wrappers for pthread_create() and
 * pthread_cond_wait(). They let the test inject a deterministic thread
 * creation failure and observe the producer entering the full-queue wait,
 * without adding test hooks to the production worker-pool API.
 */
static size_t wrapped_create_calls;
static size_t fail_on_wrapped_create_call;
static pthread_t blocked_submitter_id;
static atomic_bool blocked_submitter_id_valid = ATOMIC_VAR_INIT(false);

int __real_pthread_create(
    pthread_t *thread,
    const pthread_attr_t *attributes,
    void *(*start_routine)(void *),
    void *argument
);

int __real_pthread_cond_wait(pthread_cond_t *condition, pthread_mutex_t *mutex);

int __wrap_pthread_cond_wait(
    pthread_cond_t *condition,
    pthread_mutex_t *mutex
)
{
    if (atomic_load_explicit(
            &blocked_submitter_id_valid, memory_order_acquire) &&
        pthread_equal(pthread_self(), blocked_submitter_id)) {
        /* The producer has the queue mutex and is about to wait on not_full. */
        extern void notify_blocked_submitter_wait(void);
        notify_blocked_submitter_wait();
    }

    return __real_pthread_cond_wait(condition, mutex);
}

int __wrap_pthread_create(
    pthread_t *thread,
    const pthread_attr_t *attributes,
    void *(*start_routine)(void *),
    void *argument
)
{
    ++wrapped_create_calls;

    if (fail_on_wrapped_create_call != 0 &&
        wrapped_create_calls == fail_on_wrapped_create_call) {
        return EAGAIN;
    }

    return __real_pthread_create(
        thread,
        attributes,
        start_routine,
        argument
    );
}

typedef struct {
    pthread_mutex_t mutex;
    pthread_cond_t condition;
    bool callback_entered;
    bool release_callback;
    bool submitter_started;
    bool submitter_in_full_queue_wait;
    bool submitter_done;
    bool shutdown_done;
    worker_pool_status_t submit_status;
    worker_pool_status_t shutdown_status;
    size_t processed;
    worker_pool_t *pool;
} blocked_submit_context_t;

static blocked_submit_context_t *active_block_context;

void notify_blocked_submitter_wait(void)
{
    blocked_submit_context_t *context = active_block_context;
    assert(context != NULL);
    assert(pthread_mutex_lock(&context->mutex) == 0);
    context->submitter_in_full_queue_wait = true;
    assert(pthread_cond_broadcast(&context->condition) == 0);
    assert(pthread_mutex_unlock(&context->mutex) == 0);
}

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

static struct timespec deadline_after_seconds(time_t seconds)
{
    struct timespec deadline;

    assert(clock_gettime(CLOCK_REALTIME, &deadline) == 0);
    deadline.tv_sec += seconds;
    return deadline;
}

static void wait_for_flag(
    pthread_mutex_t *mutex,
    pthread_cond_t *condition,
    const bool *flag
)
{
    const struct timespec deadline =
        deadline_after_seconds(TEST_TIMEOUT_SECONDS);

    assert(pthread_mutex_lock(mutex) == 0);
    while (!*flag) {
        int status = pthread_cond_timedwait(condition, mutex, &deadline);
        assert(status == 0);
    }
    assert(pthread_mutex_unlock(mutex) == 0);
}

static void blocking_process_callback(
    log_task_t *task,
    size_t worker_id,
    void *opaque_context
)
{
    blocked_submit_context_t *context = opaque_context;
    (void)worker_id;

    assert(task != NULL);
    assert(pthread_mutex_lock(&context->mutex) == 0);

    ++context->processed;
    if (context->processed == 1) {
        context->callback_entered = true;
        assert(pthread_cond_broadcast(&context->condition) == 0);

        while (!context->release_callback) {
            assert(pthread_cond_wait(
                &context->condition,
                &context->mutex
            ) == 0);
        }
    }

    assert(pthread_cond_broadcast(&context->condition) == 0);
    assert(pthread_mutex_unlock(&context->mutex) == 0);
}

static void *blocked_submitter_main(void *opaque_argument)
{
    blocked_submit_context_t *context = opaque_argument;
    log_task_t *task = make_test_task();
    assert(task != NULL);

    assert(pthread_mutex_lock(&context->mutex) == 0);
    context->submitter_started = true;
    assert(pthread_cond_broadcast(&context->condition) == 0);
    assert(pthread_mutex_unlock(&context->mutex) == 0);

    blocked_submitter_id = pthread_self();
    atomic_store_explicit(
        &blocked_submitter_id_valid, true, memory_order_release
    );

    worker_pool_status_t status = worker_pool_submit(context->pool, task);
    if (status != WORKER_POOL_OK) {
        /* A rejected submission remains owned by the submitting thread. */
        destroy_log_task(task);
    }

    assert(pthread_mutex_lock(&context->mutex) == 0);
    context->submit_status = status;
    context->submitter_done = true;
    assert(pthread_cond_broadcast(&context->condition) == 0);
    assert(pthread_mutex_unlock(&context->mutex) == 0);

    return NULL;
}

static void *shutdown_main(void *opaque_argument)
{
    blocked_submit_context_t *context = opaque_argument;
    worker_pool_status_t status = worker_pool_shutdown(context->pool);

    assert(pthread_mutex_lock(&context->mutex) == 0);
    context->shutdown_status = status;
    context->shutdown_done = true;
    assert(pthread_cond_broadcast(&context->condition) == 0);
    assert(pthread_mutex_unlock(&context->mutex) == 0);

    return NULL;
}

static void test_shutdown_wakes_submitter_blocked_by_full_queue(void)
{
    blocked_submit_context_t context = {0};
    pthread_t submitter_thread;
    pthread_t shutdown_thread;

    assert(pthread_mutex_init(&context.mutex, NULL) == 0);
    assert(pthread_cond_init(&context.condition, NULL) == 0);
    active_block_context = &context;
    atomic_store_explicit(
        &blocked_submitter_id_valid, false, memory_order_release
    );

    assert(worker_pool_create(
        1,
        1,
        blocking_process_callback,
        &context,
        &context.pool
    ) == WORKER_POOL_OK);
    assert(worker_pool_start(context.pool) == WORKER_POOL_OK);

    /* The worker takes this task and blocks inside the callback. */
    log_task_t *first_task = make_test_task();
    assert(first_task != NULL);
    assert(worker_pool_submit(context.pool, first_task) == WORKER_POOL_OK);
    wait_for_flag(
        &context.mutex,
        &context.condition,
        &context.callback_entered
    );

    /* The only queue slot is now occupied while the worker is held. */
    log_task_t *queued_task = make_test_task();
    assert(queued_task != NULL);
    assert(worker_pool_submit(context.pool, queued_task) == WORKER_POOL_OK);

    assert(pthread_create(
        &submitter_thread,
        NULL,
        blocked_submitter_main,
        &context
    ) == 0);
    wait_for_flag(
        &context.mutex,
        &context.condition,
        &context.submitter_started
    );

    /*
     * The linker wrapper signals from the producer's pthread_cond_wait call.
     * At this point the producer holds the queue mutex and the queue is full;
     * shutdown's close operation will acquire that mutex after the wait
     * atomically releases it, then broadcast to wake the blocked producer.
     */
    wait_for_flag(
        &context.mutex,
        &context.condition,
        &context.submitter_in_full_queue_wait
    );

    /* Closing the queue must wake the producer; shutdown then waits for worker. */
    assert(pthread_create(
        &shutdown_thread,
        NULL,
        shutdown_main,
        &context
    ) == 0);

    wait_for_flag(
        &context.mutex,
        &context.condition,
        &context.submitter_done
    );

    assert(pthread_mutex_lock(&context.mutex) == 0);
    assert(context.submit_status == WORKER_POOL_CLOSED);
    assert(!context.shutdown_done);
    context.release_callback = true;
    assert(pthread_cond_broadcast(&context.condition) == 0);
    assert(pthread_mutex_unlock(&context.mutex) == 0);

    assert(pthread_join(submitter_thread, NULL) == 0);
    assert(pthread_join(shutdown_thread, NULL) == 0);

    assert(context.shutdown_status == WORKER_POOL_OK);
    assert(context.processed == 2);
    assert(worker_pool_destroy(context.pool) == WORKER_POOL_OK);
    active_block_context = NULL;
    atomic_store_explicit(
        &blocked_submitter_id_valid, false, memory_order_release
    );

    assert(pthread_cond_destroy(&context.condition) == 0);
    assert(pthread_mutex_destroy(&context.mutex) == 0);

    puts("[PASS] Shutdown wakes a producer blocked by a full worker queue");
}

static void no_op_callback(
    log_task_t *task,
    size_t worker_id,
    void *context
)
{
    (void)task;
    (void)worker_id;
    (void)context;
}

static void test_partial_thread_creation_failure(size_t fail_on_call)
{
    worker_pool_t *pool = NULL;

    assert(worker_pool_create(
        3,
        2,
        no_op_callback,
        NULL,
        &pool
    ) == WORKER_POOL_OK);

    wrapped_create_calls = 0;
    fail_on_wrapped_create_call = fail_on_call;

    assert(worker_pool_start(pool) == WORKER_POOL_THREAD_ERROR);
    assert(wrapped_create_calls == fail_on_call);

    /* Disable injection before running any further pthread-using code. */
    fail_on_wrapped_create_call = 0;

    /* Startup rollback must leave no worker accessing pool-owned memory. */
    assert(worker_pool_shutdown(pool) == WORKER_POOL_OK);
    assert(worker_pool_start(pool) == WORKER_POOL_ALREADY_STARTED);
    assert(worker_pool_destroy(pool) == WORKER_POOL_OK);
}

int main(void)
{
    fail_on_wrapped_create_call = 0;
    wrapped_create_calls = 0;

    test_shutdown_wakes_submitter_blocked_by_full_queue();

    test_partial_thread_creation_failure(1);
    puts("[PASS] Startup rollback when the first pthread_create fails");

    test_partial_thread_creation_failure(2);
    puts("[PASS] Startup rollback after one worker was created");

    puts("\nAll advanced worker-pool tests passed.");
    return EXIT_SUCCESS;
}
