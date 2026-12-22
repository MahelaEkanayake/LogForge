#define _POSIX_C_SOURCE 200809L

#include <assert.h>
#include <stdbool.h>
#include <stdatomic.h>
#include <pthread.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "log_processor.h"
#include "log_parser.h"

#define TEST_WORKER_COUNT 4U
#define TEST_QUEUE_CAPACITY 32U
#define TEST_VALID_RECORDS 37U
#define TEST_INVALID_RECORDS 3U
#define TEST_MALFORMED_SYNTAX_RECORDS 2U
#define TEST_TOTAL_LINES (TEST_VALID_RECORDS + TEST_INVALID_RECORDS)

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

/* Linker-wrapped parser instrumentation proves parsing is not done by producer. */
static pthread_t processor_calling_thread;
static atomic_bool capture_parser_threads;
static atomic_size_t parser_calls_on_producer;
static atomic_size_t parser_calls_on_workers;

int __real_parse_log_line(char *line, log_record_t *record);

int __wrap_parse_log_line(char *line, log_record_t *record)
{
    if (atomic_load_explicit(&capture_parser_threads, memory_order_relaxed)) {
        if (pthread_equal(pthread_self(), processor_calling_thread) != 0) {
            atomic_fetch_add_explicit(
                &parser_calls_on_producer,
                1U,
                memory_order_relaxed
            );
        } else {
            atomic_fetch_add_explicit(
                &parser_calls_on_workers,
                1U,
                memory_order_relaxed
            );
        }
    }

    return __real_parse_log_line(line, record);
}

static void initialize_callback_context(callback_context_t *context)
{
    atomic_init(&context->callback_count, 0U);
    atomic_init(&context->invalid_worker_ids, 0U);

    for (size_t worker = 0U; worker < TEST_WORKER_COUNT; worker++) {
        atomic_init(&context->worker_callback_count[worker], 0U);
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
    assert(record->timestamp != NULL);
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

static void write_valid_record(FILE *stream, size_t index)
{
    size_t category = index % 4U;

    assert(fprintf(
        stream,
        "2026-12-22T00:00:%02zuZ|%s|%s|worker-parse-message-%zu\n",
        index % 60U,
        test_levels[category],
        test_services[category],
        index
    ) > 0);
}

static int create_fixture(char path_out[static 64])
{
    char path_template[] = "/tmp/logforge_parallel_parse_XXXXXX";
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

    for (size_t index = 0U; index < TEST_VALID_RECORDS; index++) {
        write_valid_record(stream, index);

        if (index == 4U) {
            static const char malformed[] = "not-a-valid-log-record\n";
            assert(fwrite(malformed, 1U, sizeof(malformed) - 1U, stream) ==
                   sizeof(malformed) - 1U);
        }

        if (index == 12U) {
            static const char bad_severity[] =
                "2026-12-22T00:00:12Z|TRACE|api-service|invalid level\n";
            assert(fwrite(
                bad_severity,
                1U,
                sizeof(bad_severity) - 1U,
                stream
            ) == sizeof(bad_severity) - 1U);
        }
    }

    /* An embedded NUL is rejected by the raw reader before task creation. */
    static const char embedded_nul[] =
        "2026-12-22T00:00:59Z|INFO|binary-service|before\0after\n";
    assert(fwrite(
        embedded_nul,
        1U,
        sizeof(embedded_nul) - 1U,
        stream
    ) == sizeof(embedded_nul) - 1U);

    if (fclose(stream) != 0) {
        (void)unlink(path_template);
        return -1;
    }

    (void)snprintf(path_out, 64U, "%s", path_template);
    return 0;
}

static void assert_aggregate_equal(
    const log_aggregate_stats_t *expected,
    const log_aggregate_stats_t *actual
)
{
    assert(expected->records_processed == actual->records_processed);

    for (size_t level = 0U; level < LOG_LEVEL_COUNT; level++) {
        assert(expected->severity_counts[level] == actual->severity_counts[level]);
    }
}

static void assert_service_tables_equal(
    const log_service_table_t *expected,
    const log_service_table_t *actual
)
{
    assert(expected->count == actual->count);
    assert(expected->count == 4U);

    for (size_t index = 0U; index < 4U; index++) {
        const log_service_stats_t *expected_entry = NULL;
        const log_service_stats_t *actual_entry = NULL;

        assert(log_service_table_find(
            expected,
            test_services[index],
            &expected_entry
        ) == LOG_STATS_OK);
        assert(log_service_table_find(
            actual,
            test_services[index],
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

static void assert_worker_context(const callback_context_t *context)
{
    size_t total_callbacks = 0U;

    assert(atomic_load_explicit(
        &context->invalid_worker_ids,
        memory_order_relaxed
    ) == 0U);

    for (size_t worker = 0U; worker < TEST_WORKER_COUNT; worker++) {
        total_callbacks += atomic_load_explicit(
            &context->worker_callback_count[worker],
            memory_order_relaxed
        );
    }

    assert(total_callbacks == TEST_VALID_RECORDS);
    assert(atomic_load_explicit(
        &context->callback_count,
        memory_order_relaxed
    ) == TEST_VALID_RECORDS);
}

static void test_worker_parsing_matches_sequential(void)
{
    char path[64];
    assert(create_fixture(path) == 0);

    atomic_init(&capture_parser_threads, false);
    atomic_init(&parser_calls_on_producer, 0U);
    atomic_init(&parser_calls_on_workers, 0U);

    callback_context_t sequential_context;
    initialize_callback_context(&sequential_context);

    log_processor_result_t sequential_result = {0};
    assert(log_processor_run_sequential(
        path,
        count_callback,
        &sequential_context,
        &sequential_result
    ) == LOG_PROCESSOR_OK);

    assert(sequential_result.lines_read == TEST_TOTAL_LINES);
    assert(sequential_result.records_accepted == TEST_VALID_RECORDS);
    assert(sequential_result.records_processed == TEST_VALID_RECORDS);
    assert(sequential_result.invalid_records == TEST_INVALID_RECORDS);

    const size_t batch_sizes[] = {1U, 2U, 4U, 8U, 16U};

    for (size_t index = 0U;
         index < sizeof(batch_sizes) / sizeof(batch_sizes[0]);
         index++) {
        callback_context_t parallel_context;
        initialize_callback_context(&parallel_context);

        atomic_store_explicit(&parser_calls_on_producer, 0U, memory_order_relaxed);
        atomic_store_explicit(&parser_calls_on_workers, 0U, memory_order_relaxed);
        processor_calling_thread = pthread_self();
        atomic_store_explicit(&capture_parser_threads, true, memory_order_relaxed);

        log_processor_result_t parallel_result = {0};
        assert(log_processor_run_parallel_batched_parsing(
            path,
            TEST_WORKER_COUNT,
            TEST_QUEUE_CAPACITY,
            batch_sizes[index],
            count_callback,
            &parallel_context,
            &parallel_result
        ) == LOG_PROCESSOR_OK);

        atomic_store_explicit(&capture_parser_threads, false, memory_order_relaxed);

        assert(atomic_load_explicit(
            &parser_calls_on_producer,
            memory_order_relaxed
        ) == 0U);
        assert(atomic_load_explicit(
            &parser_calls_on_workers,
            memory_order_relaxed
        ) == TEST_VALID_RECORDS + TEST_MALFORMED_SYNTAX_RECORDS);

        assert(parallel_result.lines_read == sequential_result.lines_read);
        assert(parallel_result.records_accepted == TEST_VALID_RECORDS);
        assert(parallel_result.records_processed == TEST_VALID_RECORDS);
        assert(parallel_result.invalid_records == TEST_INVALID_RECORDS);
        assert_worker_context(&parallel_context);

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

    puts(
        "[PASS] Worker-side parsing matches sequential results across batch sizes"
    );
}

static void test_worker_parsing_empty_file(void)
{
    char path_template[] = "/tmp/logforge_parallel_parse_empty_XXXXXX";
    int descriptor = mkstemp(path_template);
    assert(descriptor >= 0);
    assert(close(descriptor) == 0);

    callback_context_t context;
    initialize_callback_context(&context);

    log_processor_result_t result = {0};
    assert(log_processor_run_parallel_batched_parsing(
        path_template,
        TEST_WORKER_COUNT,
        TEST_QUEUE_CAPACITY,
        8U,
        count_callback,
        &context,
        &result
    ) == LOG_PROCESSOR_OK);

    assert(result.lines_read == 0U);
    assert(result.records_accepted == 0U);
    assert(result.records_processed == 0U);
    assert(result.invalid_records == 0U);
    assert(result.aggregate_stats.records_processed == 0U);
    assert(result.service_stats.count == 0U);
    assert(atomic_load_explicit(
        &context.callback_count,
        memory_order_relaxed
    ) == 0U);

    log_processor_result_destroy(&result);
    assert(unlink(path_template) == 0);

    puts("[PASS] Worker-side parsing handles an empty file");
}

static void test_worker_parsing_argument_validation(void)
{
    log_processor_result_t result = {0};

    assert(log_processor_run_parallel_batched_parsing(
        "unused.log", TEST_WORKER_COUNT, TEST_QUEUE_CAPACITY, 0U,
        count_callback, NULL, &result
    ) == LOG_PROCESSOR_INVALID_ARGUMENT);

    assert(log_processor_run_parallel_batched_parsing(
        "unused.log", TEST_WORKER_COUNT, TEST_QUEUE_CAPACITY,
        TEST_QUEUE_CAPACITY + 1U, count_callback, NULL, &result
    ) == LOG_PROCESSOR_INVALID_ARGUMENT);

    assert(log_processor_run_parallel_batched_parsing(
        "unused.log", 0U, TEST_QUEUE_CAPACITY, 1U,
        count_callback, NULL, &result
    ) == LOG_PROCESSOR_INVALID_ARGUMENT);

    assert(log_processor_run_parallel_batched_parsing(
        "unused.log", TEST_WORKER_COUNT, 0U, 1U,
        count_callback, NULL, &result
    ) == LOG_PROCESSOR_INVALID_ARGUMENT);

    puts("[PASS] Worker-side parsing rejects invalid configuration");
}

int main(void)
{
    test_worker_parsing_matches_sequential();
    test_worker_parsing_empty_file();
    test_worker_parsing_argument_validation();

    puts("All worker-side parsing processor tests passed.");
    return EXIT_SUCCESS;
}
