#define _POSIX_C_SOURCE 200809L

#include <assert.h>
#include <errno.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "log_processor.h"

#define TEST_WORKERS 4U
#define TEST_QUEUE_CAPACITY 16U
#define TEST_VALID_RECORDS 257U
#define TEST_INVALID_RECORDS 3U

typedef struct {
    atomic_size_t callback_count;
    atomic_size_t worker_callback_count[TEST_WORKERS];
    atomic_size_t invalid_worker_ids;
} callback_context_t;

static const char *const services[] = {
    "api-service", "database", "auth-service"
};

static int fail_next_realloc;

void *__real_realloc(void *pointer, size_t size);
void *__wrap_realloc(void *pointer, size_t size)
{
    if (fail_next_realloc) {
        fail_next_realloc = 0;
        errno = ENOMEM;
        return NULL;
    }
    return __real_realloc(pointer, size);
}

static void initialize_context(callback_context_t *context)
{
    atomic_init(&context->callback_count, 0U);
    atomic_init(&context->invalid_worker_ids, 0U);
    for (size_t i = 0U; i < TEST_WORKERS; i++) {
        atomic_init(&context->worker_callback_count[i], 0U);
    }
}

static void count_callback(
    const log_record_t *record,
    size_t worker_id,
    void *opaque
)
{
    callback_context_t *context = opaque;
    assert(record != NULL);
    assert(record->timestamp != NULL);
    assert(record->service != NULL);
    assert(record->message != NULL);

    atomic_fetch_add_explicit(
        &context->callback_count, 1U, memory_order_relaxed
    );

    if (worker_id >= TEST_WORKERS) {
        atomic_fetch_add_explicit(
            &context->invalid_worker_ids, 1U, memory_order_relaxed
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
    char path_template[] = "/tmp/logforge-task-pool-processor-XXXXXX";
    int descriptor = mkstemp(path_template);
    if (descriptor < 0) {
        return -1;
    }

    FILE *stream = fdopen(descriptor, "wb");
    if (stream == NULL) {
        (void)close(descriptor);
        (void)unlink(path_template);
        return -1;
    }

    const char *levels[] = {"DEBUG", "INFO", "WARNING", "ERROR"};
    for (size_t i = 0U; i < TEST_VALID_RECORDS; i++) {
        assert(fprintf(
            stream,
            "2026-12-22T12:%02zu:%02zuZ|%s|%s|task-pool-record-%zu\n",
            (i / 60U) % 60U,
            i % 60U,
            levels[i % 4U],
            services[i % 3U],
            i
        ) > 0);
    }

    static const char malformed_one[] = "this is not a valid record\n";
    static const char malformed_two[] =
        "2026-12-22T12:00:00Z|TRACE|api-service|invalid severity\n";
    static const char malformed_three[] = "2026-12-22T12:00:00Z|INFO||empty service\n";
    assert(fwrite(malformed_one, 1U, sizeof(malformed_one) - 1U, stream) ==
           sizeof(malformed_one) - 1U);
    assert(fwrite(malformed_two, 1U, sizeof(malformed_two) - 1U, stream) ==
           sizeof(malformed_two) - 1U);
    assert(fwrite(malformed_three, 1U, sizeof(malformed_three) - 1U, stream) ==
           sizeof(malformed_three) - 1U);

    /* A NUL byte is rejected by the reader before a reusable slot is acquired. */
    static const char embedded_nul[] = {
        '2','0','2','6','-','1','2','-','2','2','|','I','N','F','O','|',
        'b','i','n','a','r','y','|','b','e','f','o','r','e','\0','a','f','t','e','r','\n'
    };
    assert(fwrite(embedded_nul, 1U, sizeof(embedded_nul), stream) ==
           sizeof(embedded_nul));

    /* Long records force lazy buffer growth; later shorter lines reuse it. */
    char long_message[4096];
    memset(long_message, 'L', sizeof(long_message) - 1U);
    long_message[sizeof(long_message) - 1U] = '\0';
    assert(fprintf(
        stream,
        "2026-12-22T12:59:59Z|ERROR|api-service|%s\n",
        long_message
    ) > 0);

    if (fclose(stream) != 0) {
        (void)unlink(path_template);
        return -1;
    }

    (void)snprintf(path_out, 64U, "%s", path_template);
    return 0;
}

static void assert_results_equal(
    const log_processor_result_t *expected,
    const log_processor_result_t *actual
)
{
    assert(actual->lines_read == expected->lines_read);
    assert(actual->records_accepted == expected->records_accepted);
    assert(actual->records_processed == expected->records_processed);
    assert(actual->invalid_records == expected->invalid_records);
    assert(actual->aggregate_stats.records_processed ==
           expected->aggregate_stats.records_processed);

    for (size_t level = 0U; level < LOG_LEVEL_COUNT; level++) {
        assert(actual->aggregate_stats.severity_counts[level] ==
               expected->aggregate_stats.severity_counts[level]);
    }

    assert(actual->service_stats.count == expected->service_stats.count);
    for (size_t i = 0U; i < sizeof(services) / sizeof(services[0]); i++) {
        const log_service_stats_t *expected_service = NULL;
        const log_service_stats_t *actual_service = NULL;
        assert(log_service_table_find(
            &expected->service_stats, services[i], &expected_service
        ) == LOG_STATS_OK);
        assert(log_service_table_find(
            &actual->service_stats, services[i], &actual_service
        ) == LOG_STATS_OK);
        assert(actual_service->records_processed ==
               expected_service->records_processed);
        for (size_t level = 0U; level < LOG_LEVEL_COUNT; level++) {
            assert(actual_service->severity_counts[level] ==
                   expected_service->severity_counts[level]);
        }
    }
}

static void test_pooled_processor_matches_sequential(void)
{
    char path[64];
    assert(create_fixture(path) == 0);

    callback_context_t sequential_context;
    initialize_context(&sequential_context);
    log_processor_result_t sequential_result = {0};

    assert(log_processor_run_sequential(
        path, count_callback, &sequential_context, &sequential_result
    ) == LOG_PROCESSOR_OK);

    assert(sequential_result.records_accepted == TEST_VALID_RECORDS + 1U);
    assert(sequential_result.records_processed == TEST_VALID_RECORDS + 1U);
    assert(sequential_result.invalid_records == TEST_INVALID_RECORDS + 1U);

    const size_t batch_sizes[] = {1U, 4U, 8U};
    const size_t pool_capacities[] = {1U, 4U, 19U};

    for (size_t i = 0U; i < sizeof(batch_sizes) / sizeof(batch_sizes[0]); i++) {
        callback_context_t parallel_context;
        initialize_context(&parallel_context);
        log_processor_result_t parallel_result = {0};

        assert(log_processor_run_parallel_batched_parsing_with_task_pool(
            path,
            TEST_WORKERS,
            TEST_QUEUE_CAPACITY,
            batch_sizes[i],
            pool_capacities[i],
            count_callback,
            &parallel_context,
            &parallel_result
        ) == LOG_PROCESSOR_OK);

        assert_results_equal(&sequential_result, &parallel_result);
        assert(atomic_load_explicit(
            &parallel_context.callback_count, memory_order_relaxed
        ) == sequential_result.records_processed);
        assert(atomic_load_explicit(
            &parallel_context.invalid_worker_ids, memory_order_relaxed
        ) == 0U);

        size_t worker_total = 0U;
        for (size_t worker = 0U; worker < TEST_WORKERS; worker++) {
            worker_total += atomic_load_explicit(
                &parallel_context.worker_callback_count[worker],
                memory_order_relaxed
            );
        }
        assert(worker_total == sequential_result.records_processed);

        log_processor_result_destroy(&parallel_result);
    }

    log_processor_result_destroy(&sequential_result);
    assert(unlink(path) == 0);
    puts("[PASS] Task-pool processor matches sequential results across capacities and batch sizes");
}

static void test_pooled_processor_empty_file(void)
{
    char path[] = "/tmp/logforge-task-pool-empty-XXXXXX";
    int descriptor = mkstemp(path);
    assert(descriptor >= 0);
    assert(close(descriptor) == 0);

    callback_context_t context;
    initialize_context(&context);
    log_processor_result_t result = {0};

    assert(log_processor_run_parallel_batched_parsing_with_task_pool(
        path, TEST_WORKERS, TEST_QUEUE_CAPACITY, 4U, 8U,
        count_callback, &context, &result
    ) == LOG_PROCESSOR_OK);

    assert(result.lines_read == 0U);
    assert(result.records_accepted == 0U);
    assert(result.records_processed == 0U);
    assert(result.invalid_records == 0U);
    assert(atomic_load_explicit(
        &context.callback_count, memory_order_relaxed
    ) == 0U);

    log_processor_result_destroy(&result);
    assert(unlink(path) == 0);
    puts("[PASS] Task-pool processor handles empty files");
}


static void test_pooled_processor_buffer_allocation_failure(void)
{
    char path[] = "/tmp/logforge-task-pool-realloc-failure-XXXXXX";
    int descriptor = mkstemp(path);
    assert(descriptor >= 0);
    FILE *stream = fdopen(descriptor, "wb");
    assert(stream != NULL);

    char message[2048];
    memset(message, 'R', sizeof(message) - 1U);
    message[sizeof(message) - 1U] = '\0';
    assert(fprintf(
        stream,
        "2026-12-22T12:00:00Z|INFO|allocation-test|%s\n",
        message
    ) > 0);
    assert(fclose(stream) == 0);

    callback_context_t context;
    initialize_context(&context);
    log_processor_result_t result = {0};

    fail_next_realloc = 1;
    assert(log_processor_run_parallel_batched_parsing_with_task_pool(
        path,
        TEST_WORKERS,
        TEST_QUEUE_CAPACITY,
        4U,
        8U,
        count_callback,
        &context,
        &result
    ) == LOG_PROCESSOR_NO_MEMORY);
    assert(fail_next_realloc == 0);
    assert(result.lines_read == 1U);
    assert(result.records_accepted == 0U);
    assert(result.records_processed == 0U);
    assert(result.invalid_records == 0U);
    assert(atomic_load_explicit(
        &context.callback_count, memory_order_relaxed
    ) == 0U);

    log_processor_result_destroy(&result);
    assert(unlink(path) == 0);
    puts("[PASS] Task-pool processor returns a slot after buffer allocation failure");
}

static void test_pooled_processor_argument_validation(void)
{
    log_processor_result_t result = {0};

    assert(log_processor_run_parallel_batched_parsing_with_task_pool(
        "unused", TEST_WORKERS, TEST_QUEUE_CAPACITY, 4U, 3U,
        count_callback, NULL, &result
    ) == LOG_PROCESSOR_INVALID_ARGUMENT);

    assert(log_processor_run_parallel_batched_parsing_with_task_pool(
        "unused", TEST_WORKERS, TEST_QUEUE_CAPACITY, 0U, 4U,
        count_callback, NULL, &result
    ) == LOG_PROCESSOR_INVALID_ARGUMENT);

    assert(log_processor_run_parallel_batched_parsing_with_task_pool(
        "unused", TEST_WORKERS, TEST_QUEUE_CAPACITY, 4U, 4U,
        NULL, NULL, &result
    ) == LOG_PROCESSOR_INVALID_ARGUMENT);

    assert(log_processor_run_parallel_batched_parsing_with_task_pool(
        "unused", 0U, TEST_QUEUE_CAPACITY, 4U, 4U,
        count_callback, NULL, &result
    ) == LOG_PROCESSOR_INVALID_ARGUMENT);

    puts("[PASS] Task-pool processor rejects invalid configuration");
}

int main(void)
{
    test_pooled_processor_matches_sequential();
    test_pooled_processor_empty_file();
    test_pooled_processor_buffer_allocation_failure();
    test_pooled_processor_argument_validation();
    puts("All task-pool processor tests passed.");
    return EXIT_SUCCESS;
}
