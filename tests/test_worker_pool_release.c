#include "worker_pool.h"

#include <assert.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>

#include "log_task_pool.h"

#define TEST_TASK_COUNT 12U
#define TEST_WORKER_COUNT 3U
#define TEST_BATCH_SIZE 4U

typedef struct {
    log_task_pool_t *task_pool;
    atomic_size_t processed_count;
    atomic_size_t released_count;
    atomic_size_t release_calls;
    atomic_size_t failures_remaining;
} release_test_context_t;

static void process_task(
    log_task_t *task,
    size_t worker_id,
    void *opaque_context
)
{
    release_test_context_t *context = opaque_context;

    assert(task != NULL);
    assert(task->buffer != NULL);
    (void)worker_id;

    (void)atomic_fetch_add_explicit(
        &context->processed_count,
        1U,
        memory_order_relaxed
    );
}

static worker_pool_status_t release_task_batch(
    log_task_t *const *tasks,
    size_t task_count,
    void *opaque_context
)
{
    release_test_context_t *context = opaque_context;

    (void)atomic_fetch_add_explicit(
        &context->release_calls,
        1U,
        memory_order_relaxed
    );

    /* Simulate an all-or-nothing transient failure without touching tasks. */
    size_t failures = atomic_load_explicit(
        &context->failures_remaining,
        memory_order_relaxed
    );
    while (failures > 0U) {
        if (atomic_compare_exchange_weak_explicit(
                &context->failures_remaining,
                &failures,
                failures - 1U,
                memory_order_relaxed,
                memory_order_relaxed
            )) {
            return WORKER_POOL_RELEASE_ERROR;
        }
    }

    log_task_pool_status_t pool_status = log_task_pool_release_batch(
        context->task_pool,
        tasks,
        task_count
    );

    if (pool_status == LOG_TASK_POOL_OK) {
        (void)atomic_fetch_add_explicit(
            &context->released_count,
            task_count,
            memory_order_relaxed
        );
        return WORKER_POOL_OK;
    }

    if (pool_status == LOG_TASK_POOL_INVALID_ARGUMENT) {
        return WORKER_POOL_INVALID_ARGUMENT;
    }
    if (pool_status == LOG_TASK_POOL_SYNC_ERROR) {
        return WORKER_POOL_SYNC_ERROR;
    }

    return WORKER_POOL_RELEASE_ERROR;
}

static void prepare_pool_tasks(
    log_task_pool_t *task_pool,
    log_task_t **tasks,
    size_t task_count
)
{
    size_t acquired_count = 0U;

    assert(log_task_pool_acquire_batch(
        task_pool,
        task_count,
        tasks,
        &acquired_count
    ) == LOG_TASK_POOL_OK);
    assert(acquired_count == task_count);

    for (size_t i = 0U; i < task_count; i++) {
        assert(log_task_pool_set_input(
            task_pool,
            tasks[i],
            "2026-12-22T10:00:00Z INFO logforge-test reusable task"
        ) == LOG_TASK_POOL_OK);
    }
}

static void submit_every_task(
    worker_pool_t *worker_pool,
    log_task_t *const *tasks,
    size_t task_count
)
{
    size_t offset = 0U;

    while (offset < task_count) {
        size_t submitted_count = 0U;
        worker_pool_status_t status = worker_pool_submit_batch(
            worker_pool,
            &tasks[offset],
            task_count - offset,
            &submitted_count
        );

        assert(status == WORKER_POOL_OK);
        assert(submitted_count > 0U);
        offset += submitted_count;
    }
}

static void assert_all_tasks_reusable(
    log_task_pool_t *task_pool,
    size_t task_count
)
{
    log_task_t *tasks[TEST_TASK_COUNT] = {0};
    size_t acquired_count = 0U;

    assert(task_count <= TEST_TASK_COUNT);
    assert(log_task_pool_acquire_batch(
        task_pool,
        task_count,
        tasks,
        &acquired_count
    ) == LOG_TASK_POOL_OK);
    assert(acquired_count == task_count);
    assert(log_task_pool_release_batch(
        task_pool,
        tasks,
        acquired_count
    ) == LOG_TASK_POOL_OK);
}

static void test_custom_batch_release_recycles_tasks(void)
{
    release_test_context_t context = {0};
    worker_pool_t *worker_pool = NULL;
    log_task_t *tasks[TEST_TASK_COUNT] = {0};

    assert(log_task_pool_create(TEST_TASK_COUNT, &context.task_pool) ==
           LOG_TASK_POOL_OK);
    atomic_init(&context.processed_count, 0U);
    atomic_init(&context.released_count, 0U);
    atomic_init(&context.release_calls, 0U);
    atomic_init(&context.failures_remaining, 0U);

    prepare_pool_tasks(context.task_pool, tasks, TEST_TASK_COUNT);

    assert(worker_pool_create_with_batch_size_and_release(
        TEST_WORKER_COUNT,
        TEST_TASK_COUNT,
        TEST_BATCH_SIZE,
        process_task,
        release_task_batch,
        &context,
        &worker_pool
    ) == WORKER_POOL_OK);
    assert(worker_pool_start(worker_pool) == WORKER_POOL_OK);

    submit_every_task(worker_pool, tasks, TEST_TASK_COUNT);

    assert(worker_pool_shutdown(worker_pool) == WORKER_POOL_OK);
    assert(atomic_load_explicit(
        &context.processed_count,
        memory_order_relaxed
    ) == TEST_TASK_COUNT);
    assert(atomic_load_explicit(
        &context.released_count,
        memory_order_relaxed
    ) == TEST_TASK_COUNT);
    assert(atomic_load_explicit(
        &context.release_calls,
        memory_order_relaxed
    ) > 0U);

    /* A full reacquisition proves every processed slot returned to its pool. */
    assert_all_tasks_reusable(context.task_pool, TEST_TASK_COUNT);

    assert(worker_pool_destroy(worker_pool) == WORKER_POOL_OK);
    assert(log_task_pool_destroy(context.task_pool) == LOG_TASK_POOL_OK);

    puts("[PASS] Custom batch release returns processed tasks to the reusable pool");
}

static void test_release_failure_retries_and_drains_queue(void)
{
    release_test_context_t context = {0};
    worker_pool_t *worker_pool = NULL;
    log_task_t *tasks[TEST_TASK_COUNT] = {0};

    assert(log_task_pool_create(TEST_TASK_COUNT, &context.task_pool) ==
           LOG_TASK_POOL_OK);
    atomic_init(&context.processed_count, 0U);
    atomic_init(&context.released_count, 0U);
    atomic_init(&context.release_calls, 0U);
    atomic_init(&context.failures_remaining, 2U);

    prepare_pool_tasks(context.task_pool, tasks, TEST_TASK_COUNT);

    /* One worker makes the first failed release deterministic to recover. */
    assert(worker_pool_create_with_batch_size_and_release(
        1U,
        TEST_TASK_COUNT,
        2U,
        process_task,
        release_task_batch,
        &context,
        &worker_pool
    ) == WORKER_POOL_OK);
    assert(worker_pool_start(worker_pool) == WORKER_POOL_OK);

    submit_every_task(worker_pool, tasks, TEST_TASK_COUNT);

    /* First shutdown observes a second failure and must retain ownership. */
    assert(worker_pool_shutdown(worker_pool) == WORKER_POOL_RELEASE_ERROR);
    assert(worker_pool_destroy(worker_pool) == WORKER_POOL_NOT_SHUTDOWN);

    /* A later retry succeeds, then queued-but-unprocessed tasks are released. */
    assert(worker_pool_shutdown(worker_pool) == WORKER_POOL_OK);
    assert(atomic_load_explicit(
        &context.processed_count,
        memory_order_relaxed
    ) > 0U);
    assert(atomic_load_explicit(
        &context.processed_count,
        memory_order_relaxed
    ) < TEST_TASK_COUNT);
    assert(atomic_load_explicit(
        &context.released_count,
        memory_order_relaxed
    ) == TEST_TASK_COUNT);
    assert(atomic_load_explicit(
        &context.release_calls,
        memory_order_relaxed
    ) >= 4U);

    assert_all_tasks_reusable(context.task_pool, TEST_TASK_COUNT);

    assert(worker_pool_destroy(worker_pool) == WORKER_POOL_OK);
    assert(log_task_pool_destroy(context.task_pool) == LOG_TASK_POOL_OK);

    puts("[PASS] Release failure retains ownership, retries, and drains queued tasks");
}

static void test_single_task_custom_release_constructor(void)
{
    release_test_context_t context = {0};
    worker_pool_t *worker_pool = NULL;
    log_task_t *tasks[1] = {0};

    assert(log_task_pool_create(1U, &context.task_pool) == LOG_TASK_POOL_OK);
    atomic_init(&context.processed_count, 0U);
    atomic_init(&context.released_count, 0U);
    atomic_init(&context.release_calls, 0U);
    atomic_init(&context.failures_remaining, 0U);
    prepare_pool_tasks(context.task_pool, tasks, 1U);

    assert(worker_pool_create_with_release(
        1U,
        1U,
        process_task,
        release_task_batch,
        &context,
        &worker_pool
    ) == WORKER_POOL_OK);
    assert(worker_pool_start(worker_pool) == WORKER_POOL_OK);
    assert(worker_pool_submit(worker_pool, tasks[0]) == WORKER_POOL_OK);
    assert(worker_pool_shutdown(worker_pool) == WORKER_POOL_OK);

    assert(atomic_load_explicit(
        &context.processed_count,
        memory_order_relaxed
    ) == 1U);
    assert(atomic_load_explicit(
        &context.released_count,
        memory_order_relaxed
    ) == 1U);

    assert(worker_pool_destroy(worker_pool) == WORKER_POOL_OK);
    assert(log_task_pool_destroy(context.task_pool) == LOG_TASK_POOL_OK);

    puts("[PASS] Single-task custom release constructor preserves legacy queue path");
}

int main(void)
{
    test_custom_batch_release_recycles_tasks();
    test_release_failure_retries_and_drains_queue();
    test_single_task_custom_release_constructor();

    puts("\nAll worker-pool custom-release tests passed.");
    return EXIT_SUCCESS;
}
