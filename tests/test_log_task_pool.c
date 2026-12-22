#define _POSIX_C_SOURCE 200809L

#include <assert.h>
#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "log_task_pool.h"

static atomic_size_t realloc_call_count;
static atomic_bool fail_next_realloc;
static atomic_bool fail_next_broadcast;

void *__real_realloc(void *pointer, size_t size);
int __real_pthread_cond_broadcast(pthread_cond_t *condition);

int __wrap_pthread_cond_broadcast(pthread_cond_t *condition)
{
    if (atomic_exchange_explicit(
            &fail_next_broadcast,
            false,
            memory_order_relaxed)) {
        return EINVAL;
    }

    return __real_pthread_cond_broadcast(condition);
}

void *__wrap_realloc(void *pointer, size_t size)
{
    (void)atomic_fetch_add_explicit(
        &realloc_call_count,
        1U,
        memory_order_relaxed
    );

    if (atomic_exchange_explicit(
            &fail_next_realloc,
            false,
            memory_order_relaxed)) {
        return NULL;
    }

    return __real_realloc(pointer, size);
}

static size_t realloc_calls(void)
{
    return atomic_load_explicit(&realloc_call_count, memory_order_relaxed);
}

static void fail_one_realloc(void)
{
    atomic_store_explicit(&fail_next_realloc, true, memory_order_relaxed);
}

static void fail_one_broadcast(void)
{
    atomic_store_explicit(&fail_next_broadcast, true, memory_order_relaxed);
}

static void make_long_record(char *buffer, size_t capacity, size_t message_length)
{
    static const char prefix[] = "2026-12-22T12:00:00Z|INFO|pool-test|";
    size_t prefix_length = sizeof(prefix) - 1U;

    assert(capacity > prefix_length + message_length);
    memcpy(buffer, prefix, prefix_length);
    memset(buffer + prefix_length, 'x', message_length);
    buffer[prefix_length + message_length] = '\0';
}

static void test_invalid_arguments_and_capacity(void)
{
    log_task_pool_t *pool = NULL;

    assert(log_task_pool_create(0U, &pool) ==
           LOG_TASK_POOL_INVALID_ARGUMENT);
    assert(pool == NULL);
    assert(log_task_pool_create(2U, NULL) ==
           LOG_TASK_POOL_INVALID_ARGUMENT);
    assert(log_task_pool_create(SIZE_MAX, &pool) ==
           LOG_TASK_POOL_NO_MEMORY);
    assert(pool == NULL);
    assert(log_task_pool_capacity(NULL) == 0U);
    assert(log_task_pool_destroy(NULL) ==
           LOG_TASK_POOL_INVALID_ARGUMENT);

    assert(log_task_pool_create(3U, &pool) == LOG_TASK_POOL_OK);
    assert(pool != NULL);
    assert(log_task_pool_capacity(pool) == 3U);

    log_task_pool_t *occupied = pool;
    assert(log_task_pool_create(3U, &occupied) ==
           LOG_TASK_POOL_INVALID_ARGUMENT);
    assert(occupied == pool);

    assert(log_task_pool_destroy(pool) == LOG_TASK_POOL_OK);

    printf("[PASS] Pool creation, capacity and invalid arguments\n");
}

static void test_partial_batch_acquisition_and_atomic_release(void)
{
    log_task_pool_t *pool = NULL;
    assert(log_task_pool_create(4U, &pool) == LOG_TASK_POOL_OK);

    log_task_t *first[3] = {NULL, NULL, NULL};
    size_t first_count = 0U;
    assert(log_task_pool_acquire_batch(pool, 3U, first, &first_count) ==
           LOG_TASK_POOL_OK);
    assert(first_count == 3U);

    log_task_t *second[3] = {NULL, NULL, NULL};
    size_t second_count = 0U;
    assert(log_task_pool_acquire_batch(pool, 3U, second, &second_count) ==
           LOG_TASK_POOL_OK);
    assert(second_count == 1U);
    assert(second[1] == NULL && second[2] == NULL);

    assert(log_task_pool_destroy(pool) == LOG_TASK_POOL_BUSY);

    /* Duplicate entries invalidate the whole release; neither slot is freed. */
    log_task_t *duplicate[2] = {first[0], first[0]};
    assert(log_task_pool_release_batch(pool, duplicate, 2U) ==
           LOG_TASK_POOL_INVALID_ARGUMENT);

    log_task_t *all_tasks[4] = {
        first[0], first[1], first[2], second[0]
    };
    assert(log_task_pool_release_batch(pool, all_tasks, 4U) ==
           LOG_TASK_POOL_OK);

    /* A task from another allocation is not a member of this pool. */
    log_task_t *foreign = NULL;
    assert(create_raw_log_task_with_status(
               "2026-12-22T12:00:00Z|INFO|foreign|task", &foreign) ==
           LOG_TASK_OK);
    log_task_t *foreign_batch[1] = {foreign};
    assert(log_task_pool_release_batch(pool, foreign_batch, 1U) ==
           LOG_TASK_POOL_INVALID_ARGUMENT);
    destroy_log_task(foreign);

    assert(log_task_pool_destroy(pool) == LOG_TASK_POOL_OK);

    printf("[PASS] Partial acquisition, busy destroy and all-or-nothing release\n");
}

static void test_output_ownership_and_invalid_pool_operations(void)
{
    log_task_pool_t *pool = NULL;
    assert(log_task_pool_create(2U, &pool) == LOG_TASK_POOL_OK);

    size_t acquired_count = 99U;
    assert(log_task_pool_acquire_batch(NULL, 1U, NULL, &acquired_count) ==
           LOG_TASK_POOL_INVALID_ARGUMENT);
    assert(acquired_count == 0U);

    log_task_t *occupied_output[1] = {(log_task_t *)(uintptr_t)1U};
    assert(log_task_pool_acquire_batch(
               pool, 1U, occupied_output, &acquired_count) ==
           LOG_TASK_POOL_INVALID_ARGUMENT);
    assert(acquired_count == 0U);

    log_task_t *tasks[2] = {NULL, NULL};
    assert(log_task_pool_acquire_batch(pool, 2U, tasks, &acquired_count) ==
           LOG_TASK_POOL_OK);
    assert(acquired_count == 2U);

    assert(log_task_pool_set_input(pool, NULL, "input") ==
           LOG_TASK_POOL_INVALID_ARGUMENT);
    assert(log_task_pool_set_input(pool, tasks[0], NULL) ==
           LOG_TASK_POOL_INVALID_ARGUMENT);

    log_task_t *foreign = NULL;
    assert(create_raw_log_task_with_status(
               "2026-12-22T12:00:00Z|INFO|foreign|input", &foreign) ==
           LOG_TASK_OK);
    assert(log_task_pool_set_input(pool, foreign, "input") ==
           LOG_TASK_POOL_INVALID_ARGUMENT);
    destroy_log_task(foreign);

    log_task_t *empty_release[1] = {NULL};
    assert(log_task_pool_release_batch(pool, empty_release, 1U) ==
           LOG_TASK_POOL_INVALID_ARGUMENT);
    assert(log_task_pool_release_batch(pool, tasks, 2U) == LOG_TASK_POOL_OK);
    assert(log_task_pool_release_batch(pool, tasks, 2U) ==
           LOG_TASK_POOL_INVALID_ARGUMENT);

    assert(log_task_pool_destroy(pool) == LOG_TASK_POOL_OK);

    printf("[PASS] Output ownership, invalid operations and double-release rejection\n");
}

static void test_input_buffer_reuse_growth_and_failure(void)
{
    const char *short_input =
        "2026-12-22T12:00:00Z|INFO|pool-test|short";
    char long_input[256];
    char larger_input[512];
    char failed_growth_input[768];
    make_long_record(long_input, sizeof(long_input), 80U);
    make_long_record(larger_input, sizeof(larger_input), 180U);
    make_long_record(failed_growth_input, sizeof(failed_growth_input), 300U);

    log_task_pool_t *pool = NULL;
    assert(log_task_pool_create(1U, &pool) == LOG_TASK_POOL_OK);

    log_task_t *tasks[1] = {NULL};
    size_t acquired_count = 0U;
    assert(log_task_pool_acquire_batch(pool, 1U, tasks, &acquired_count) ==
           LOG_TASK_POOL_OK);
    assert(acquired_count == 1U);

    size_t calls_before = realloc_calls();
    assert(log_task_pool_set_input(pool, tasks[0], long_input) ==
           LOG_TASK_POOL_OK);
    size_t calls_after_initial = realloc_calls();
    assert(calls_after_initial == calls_before + 1U);
    char *original_buffer = tasks[0]->buffer;
    assert(parse_log_task_with_status(tasks[0]) == LOG_TASK_OK);
    assert(tasks[0]->parsed);

    assert(log_task_pool_release_batch(pool, tasks, 1U) == LOG_TASK_POOL_OK);

    tasks[0] = NULL;
    assert(log_task_pool_acquire_batch(pool, 1U, tasks, &acquired_count) ==
           LOG_TASK_POOL_OK);
    assert(tasks[0]->buffer == original_buffer);
    assert(!tasks[0]->parsed);
    assert(tasks[0]->record.timestamp == NULL);

    assert(log_task_pool_set_input(pool, tasks[0], short_input) ==
           LOG_TASK_POOL_OK);
    assert(tasks[0]->buffer == original_buffer);
    assert(realloc_calls() == calls_after_initial);
    assert(parse_log_task_with_status(tasks[0]) == LOG_TASK_OK);
    assert(strcmp(tasks[0]->record.message, "short") == 0);

    fail_one_realloc();
    assert(log_task_pool_set_input(pool, tasks[0], failed_growth_input) ==
           LOG_TASK_POOL_NO_MEMORY);
    assert(tasks[0]->parsed);
    assert(strcmp(tasks[0]->record.service, "pool-test") == 0);
    assert(strcmp(tasks[0]->record.message, "short") == 0);

    assert(log_task_pool_set_input(pool, tasks[0], larger_input) ==
           LOG_TASK_POOL_OK);
    assert(!tasks[0]->parsed);
    assert(parse_log_task_with_status(tasks[0]) == LOG_TASK_OK);
    assert(strlen(tasks[0]->record.message) == 180U);

    assert(log_task_pool_release_batch(pool, tasks, 1U) == LOG_TASK_POOL_OK);
    assert(log_task_pool_destroy(pool) == LOG_TASK_POOL_OK);

    printf("[PASS] Buffer reuse, growth and allocation-failure preservation\n");
}

typedef struct {
    log_task_pool_t *pool;
    atomic_bool started;
    atomic_bool finished;
    log_task_pool_status_t status;
} blocked_acquirer_t;

static void *blocked_acquirer_main(void *argument)
{
    blocked_acquirer_t *context = argument;
    log_task_t *tasks[1] = {NULL};
    size_t acquired_count = 0U;

    atomic_store_explicit(&context->started, true, memory_order_release);
    context->status = log_task_pool_acquire_batch(
        context->pool, 1U, tasks, &acquired_count
    );

    if (context->status == LOG_TASK_POOL_OK) {
        assert(acquired_count == 1U);
        assert(log_task_pool_set_input(
                   context->pool,
                   tasks[0],
                   "2026-12-22T12:00:00Z|INFO|blocking|woken") ==
               LOG_TASK_POOL_OK);
        assert(log_task_pool_release_batch(context->pool, tasks, 1U) ==
               LOG_TASK_POOL_OK);
    }

    atomic_store_explicit(&context->finished, true, memory_order_release);
    return NULL;
}

static void pause_briefly(void)
{
    struct timespec delay = {.tv_sec = 0, .tv_nsec = 30L * 1000L * 1000L};
    while (nanosleep(&delay, &delay) == -1) {
        /* Continue sleeping for the remaining interval. */
    }
}

static void test_blocking_acquisition_wakes_after_release(void)
{
    log_task_pool_t *pool = NULL;
    assert(log_task_pool_create(1U, &pool) == LOG_TASK_POOL_OK);

    log_task_t *held[1] = {NULL};
    size_t acquired_count = 0U;
    assert(log_task_pool_acquire_batch(pool, 1U, held, &acquired_count) ==
           LOG_TASK_POOL_OK);

    blocked_acquirer_t context = {
        .pool = pool,
        .started = ATOMIC_VAR_INIT(false),
        .finished = ATOMIC_VAR_INIT(false),
        .status = LOG_TASK_POOL_SYNC_ERROR
    };

    pthread_t thread;
    assert(pthread_create(&thread, NULL, blocked_acquirer_main, &context) == 0);

    while (!atomic_load_explicit(&context.started, memory_order_acquire)) {
        pause_briefly();
    }

    pause_briefly();
    assert(!atomic_load_explicit(&context.finished, memory_order_acquire));

    assert(log_task_pool_release_batch(pool, held, 1U) == LOG_TASK_POOL_OK);
    assert(pthread_join(thread, NULL) == 0);
    assert(context.status == LOG_TASK_POOL_OK);
    assert(atomic_load_explicit(&context.finished, memory_order_acquire));

    assert(log_task_pool_destroy(pool) == LOG_TASK_POOL_OK);

    printf("[PASS] Empty-pool acquisition blocks and wakes on release\n");
}

typedef struct {
    log_task_pool_t *pool;
    size_t worker_id;
    size_t iterations;
} stress_context_t;

static void *pool_stress_worker(void *argument)
{
    stress_context_t *context = argument;

    for (size_t i = 0U; i < context->iterations; i++) {
        log_task_t *tasks[1] = {NULL};
        size_t acquired_count = 0U;
        char input[160];

        int written = snprintf(
            input,
            sizeof(input),
            "2026-12-22T12:00:00Z|INFO|pool-thread-%zu|iteration-%zu",
            context->worker_id,
            i
        );
        assert(written >= 0 && (size_t)written < sizeof(input));

        assert(log_task_pool_acquire_batch(
                   context->pool, 1U, tasks, &acquired_count) ==
               LOG_TASK_POOL_OK);
        assert(acquired_count == 1U);
        assert(log_task_pool_set_input(context->pool, tasks[0], input) ==
               LOG_TASK_POOL_OK);
        assert(parse_log_task_with_status(tasks[0]) == LOG_TASK_OK);
        assert(tasks[0]->parsed);
        assert(strcmp(tasks[0]->record.service,
                      context->worker_id == 0U ? "pool-thread-0" :
                      context->worker_id == 1U ? "pool-thread-1" :
                      context->worker_id == 2U ? "pool-thread-2" :
                                                 "pool-thread-3") == 0);
        assert(log_task_pool_release_batch(context->pool, tasks, 1U) ==
               LOG_TASK_POOL_OK);
    }

    return NULL;
}

static void test_concurrent_acquire_prepare_parse_release(void)
{
    enum { THREAD_COUNT = 4 };
    pthread_t threads[THREAD_COUNT];
    stress_context_t contexts[THREAD_COUNT];

    log_task_pool_t *pool = NULL;
    assert(log_task_pool_create(8U, &pool) == LOG_TASK_POOL_OK);

    for (size_t i = 0U; i < THREAD_COUNT; i++) {
        contexts[i].pool = pool;
        contexts[i].worker_id = i;
        contexts[i].iterations = 500U;
        assert(pthread_create(
                   &threads[i], NULL, pool_stress_worker, &contexts[i]) == 0);
    }

    for (size_t i = 0U; i < THREAD_COUNT; i++) {
        assert(pthread_join(threads[i], NULL) == 0);
    }

    assert(log_task_pool_destroy(pool) == LOG_TASK_POOL_OK);

    printf("[PASS] Concurrent acquire, prepare, parse and release stress\n");
}


static void test_release_broadcast_failure_preserves_ownership(void)
{
    log_task_pool_t *pool = NULL;
    assert(log_task_pool_create(1U, &pool) == LOG_TASK_POOL_OK);

    log_task_t *tasks[1] = {NULL};
    size_t acquired_count = 0U;
    assert(log_task_pool_acquire_batch(pool, 1U, tasks, &acquired_count) ==
           LOG_TASK_POOL_OK);
    assert(acquired_count == 1U);

    fail_one_broadcast();
    assert(log_task_pool_release_batch(pool, tasks, 1U) ==
           LOG_TASK_POOL_SYNC_ERROR);

    /* The failed release did not return the slot to the free list. */
    assert(log_task_pool_destroy(pool) == LOG_TASK_POOL_BUSY);

    /* Retrying the same batch is safe because ownership never changed. */
    assert(log_task_pool_release_batch(pool, tasks, 1U) == LOG_TASK_POOL_OK);
    assert(log_task_pool_destroy(pool) == LOG_TASK_POOL_OK);

    puts("[PASS] Release broadcast failure preserves task ownership for retry");
}

int main(void)
{
    atomic_init(&realloc_call_count, 0U);
    atomic_init(&fail_next_realloc, false);
    atomic_init(&fail_next_broadcast, false);

    test_invalid_arguments_and_capacity();
    test_partial_batch_acquisition_and_atomic_release();
    test_output_ownership_and_invalid_pool_operations();
    test_input_buffer_reuse_growth_and_failure();
    test_blocking_acquisition_wakes_after_release();
    test_concurrent_acquire_prepare_parse_release();
    test_release_broadcast_failure_preserves_ownership();

    puts("All task pool tests passed.");
    return 0;
}
