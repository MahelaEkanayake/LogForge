#define _POSIX_C_SOURCE 200809L

#include <assert.h>
#include <stdatomic.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "log_processor.h"

#define TEST_WORKER_COUNT 4U
#define TEST_QUEUE_CAPACITY 32U
#define TEST_VALID_RECORDS 23U
#define TEST_INVALID_RECORDS 2U

static const char *const test_services[] = {
    "auth-service",
    "api-service",
    "database-service",
    "payment-service"
};

static const char *const test_levels[] = {
    "DEBUG",
    "INFO",
    "WARNING",
    "ERROR"
};

typedef struct {
    atomic_size_t callback_count;
    atomic_size_t worker_callback_count[TEST_WORKER_COUNT];
    atomic_size_t invalid_worker_ids;
} callback_context_t;

static void initialize_callback_context(callback_context_t *context)
{
    atomic_init(&context->callback_count, 0U);
    atomic_init(&context->invalid_worker_ids, 0U);

    for (size_t i = 0U; i < TEST_WORKER_COUNT; i++) {
        atomic_init(&context->worker_callback_count[i], 0U);
    }
}

static void count_callback(
    const log_record_t *record,
    size_t worker_id,
    void *context_pointer
)
{
    callback_context_t *context = context_pointer;

    assert(record != NULL);
    assert(record->service != NULL);
    assert(record->message != NULL);

    atomic_fetch_add_explicit(
        &context->callback_count,
        1U,
        memory_order_relaxed
    );

    if (worker_id >= TEST_WORKER_COUNT) {
        atomic_fetch_add_explicit(
            &context->invalid_worker_ids,
            1U,
            memory_order_relaxed
        );
        return;
    }

    atomic_fetch_add_explicit(
        &context->worker_callback_count[worker_id],
        1U,
        memory_order_relaxed
    );
}

static int create_fixture(char path_out[static 64])
{
    char path_template[] = "/tmp/logforge_batched_processor_XXXXXX";
    int descriptor = mkstemp(path_template);

    if (descriptor < 0) {
        return -1;
    }

    FILE *stream = fdopen(descriptor, "w");
    if (stream == NULL) {
        (void)close(descriptor);
        (void)unlink(path_template);
        return -1;
    }

    for (size_t i = 0U; i < TEST_VALID_RECORDS; i++) {
        size_t category = i % 4U;

        if (fprintf(
                stream,
                "2026-12-22T00:00:%02zuZ|%s|%s|message-%zu\n",
                i,
                test_levels[category],
                test_services[category],
                i
            ) < 0) {
            (void)fclose(stream);
            (void)unlink(path_template);
            return -1;
        }

        if (i == 5U || i == 17U) {
            if (fprintf(stream, "this-is-not-a-valid-log-record\n") < 0) {
                (void)fclose(stream);
                (void)unlink(path_template);
                return -1;
            }
        }
    }

    if (fclose(stream) != 0) {
        (void)unlink(path_template);
        return -1;
    }

    (void)snprintf(path_out, 64U, "%s", path_template);
    return 0;
}

static void assert_aggregate_equal(
    const log_aggregate_stats_t *left,
    const log_aggregate_stats_t *right
)
{
    assert(left->records_processed == right->records_processed);

    for (size_t level = 0U; level < LOG_LEVEL_COUNT; level++) {
        assert(left->severity_counts[level] == right->severity_counts[level]);
    }
}

static void assert_service_tables_equal(
    const log_service_table_t *expected,
    const log_service_table_t *actual
)
{
    assert(expected->count == actual->count);
    assert(expected->count == 4U);

    for (size_t i = 0U; i < 4U; i++) {
        const log_service_stats_t *expected_entry = NULL;
        const log_service_stats_t *actual_entry = NULL;

        assert(log_service_table_find(
            expected,
            test_services[i],
            &expected_entry
        ) == LOG_STATS_OK);
        assert(log_service_table_find(
            actual,
            test_services[i],
            &actual_entry
        ) == LOG_STATS_OK);

        assert(expected_entry->records_processed == actual_entry->records_processed);

        for (size_t level = 0U; level < LOG_LEVEL_COUNT; level++) {
            assert(
                expected_entry->severity_counts[level] ==
                actual_entry->severity_counts[level]
            );
        }
    }
}

static void test_batched_results_match_sequential_results(void)
{
    char path[64];
    assert(create_fixture(path) == 0);

    callback_context_t sequential_context;
    initialize_callback_context(&sequential_context);

    log_processor_result_t sequential_result = {0};
    assert(log_processor_run_sequential(
        path,
        count_callback,
        &sequential_context,
        &sequential_result
    ) == LOG_PROCESSOR_OK);

    assert(sequential_result.lines_read ==
           TEST_VALID_RECORDS + TEST_INVALID_RECORDS);
    assert(sequential_result.records_accepted == TEST_VALID_RECORDS);
    assert(sequential_result.records_processed == TEST_VALID_RECORDS);
    assert(sequential_result.invalid_records == TEST_INVALID_RECORDS);
    assert(atomic_load_explicit(
        &sequential_context.callback_count,
        memory_order_relaxed
    ) == TEST_VALID_RECORDS);

    const size_t batch_sizes[] = {1U, 2U, 4U, 8U, 16U};

    for (size_t index = 0U;
         index < sizeof(batch_sizes) / sizeof(batch_sizes[0]);
         index++) {
        callback_context_t parallel_context;
        initialize_callback_context(&parallel_context);

        log_processor_result_t parallel_result = {0};

        assert(log_processor_run_parallel_batched(
            path,
            TEST_WORKER_COUNT,
            TEST_QUEUE_CAPACITY,
            batch_sizes[index],
            count_callback,
            &parallel_context,
            &parallel_result
        ) == LOG_PROCESSOR_OK);

        assert(parallel_result.lines_read == sequential_result.lines_read);
        assert(parallel_result.records_accepted == TEST_VALID_RECORDS);
        assert(parallel_result.records_processed == TEST_VALID_RECORDS);
        assert(parallel_result.invalid_records == TEST_INVALID_RECORDS);

        assert(atomic_load_explicit(
            &parallel_context.callback_count,
            memory_order_relaxed
        ) == TEST_VALID_RECORDS);
        assert(atomic_load_explicit(
            &parallel_context.invalid_worker_ids,
            memory_order_relaxed
        ) == 0U);

        assert_aggregate_equal(
            &sequential_result.aggregate_stats,
            &parallel_result.aggregate_stats
        );
        assert_service_tables_equal(
            &sequential_result.service_stats,
            &parallel_result.service_stats
        );

        log_processor_result_destroy(&parallel_result);
    }

    log_processor_result_destroy(&sequential_result);
    assert(unlink(path) == 0);

    puts("[PASS] Batched processing matches sequential results across batch sizes");
}

static void test_batched_argument_validation(void)
{
    log_processor_result_t result = {0};

    assert(log_processor_run_parallel_batched(
        "unused.log",
        TEST_WORKER_COUNT,
        TEST_QUEUE_CAPACITY,
        0U,
        count_callback,
        NULL,
        &result
    ) == LOG_PROCESSOR_INVALID_ARGUMENT);

    assert(log_processor_run_parallel_batched(
        "unused.log",
        TEST_WORKER_COUNT,
        TEST_QUEUE_CAPACITY,
        TEST_QUEUE_CAPACITY + 1U,
        count_callback,
        NULL,
        &result
    ) == LOG_PROCESSOR_INVALID_ARGUMENT);

    assert(log_processor_run_parallel_batched(
        "unused.log",
        0U,
        TEST_QUEUE_CAPACITY,
        1U,
        count_callback,
        NULL,
        &result
    ) == LOG_PROCESSOR_INVALID_ARGUMENT);

    assert(log_processor_run_parallel_batched(
        "unused.log",
        TEST_WORKER_COUNT,
        0U,
        1U,
        count_callback,
        NULL,
        &result
    ) == LOG_PROCESSOR_INVALID_ARGUMENT);

    puts("[PASS] Batched processor rejects invalid batch and pool configuration");
}

int main(void)
{
    test_batched_results_match_sequential_results();
    test_batched_argument_validation();

    puts("All batched log processor tests passed.");
    return EXIT_SUCCESS;
}
