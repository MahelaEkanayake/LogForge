#define _POSIX_C_SOURCE 200809L

#include <assert.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "log_processor.h"

#define UNIQUE_SERVICE_COUNT ((size_t)4096)
#define SHARED_SERVICE_RECORD_COUNT ((size_t)128)
#define TOTAL_RECORD_COUNT \
    (UNIQUE_SERVICE_COUNT + SHARED_SERVICE_RECORD_COUNT)
#define PARALLEL_WORKER_COUNT ((size_t)4)
#define PARALLEL_QUEUE_CAPACITY ((size_t)17)

static const char *const severity_names[LOG_LEVEL_COUNT] = {
    "DEBUG",
    "INFO",
    "WARNING",
    "ERROR"
};

typedef struct {
    atomic_size_t callback_count;
} callback_context_t;

static void discard_record(
    const log_record_t *record,
    size_t worker_id,
    void *context
)
{
    callback_context_t *callback_context = context;

    (void)worker_id;

    assert(record != NULL);
    assert(record->timestamp != NULL);
    assert(record->service != NULL);
    assert(record->service[0] != '\0');
    assert(record->message != NULL);
    assert(record->level >= LOG_DEBUG);
    assert(record->level < LOG_LEVEL_COUNT);

    (void)atomic_fetch_add_explicit(
        &callback_context->callback_count,
        1U,
        memory_order_relaxed
    );
}

static void create_high_cardinality_input(char *path, size_t path_size)
{
    static const char template[] = "/tmp/logforge-cardinality-XXXXXX";
    int file_descriptor;
    FILE *stream;

    assert(path != NULL);
    assert(path_size >= sizeof(template));

    memcpy(path, template, sizeof(template));
    file_descriptor = mkstemp(path);
    assert(file_descriptor >= 0);

    stream = fdopen(file_descriptor, "w");
    if (stream == NULL) {
        (void)close(file_descriptor);
        (void)unlink(path);
        assert(stream != NULL);
    }

    for (size_t index = 0; index < UNIQUE_SERVICE_COUNT; index++) {
        char service_name[32];
        log_level_t level = (log_level_t)(index % (size_t)LOG_LEVEL_COUNT);
        int name_length = snprintf(
            service_name,
            sizeof(service_name),
            "service_%05zu",
            index
        );

        assert(name_length > 0);
        assert((size_t)name_length < sizeof(service_name));
        assert(fprintf(
            stream,
            "2026-12-21T10:00:00Z|%s|%s|high-cardinality record %zu\n",
            severity_names[level],
            service_name,
            index
        ) > 0);
    }

    for (size_t index = 0; index < SHARED_SERVICE_RECORD_COUNT; index++) {
        log_level_t level = (log_level_t)(index % (size_t)LOG_LEVEL_COUNT);

        assert(fprintf(
            stream,
            "2026-12-21T10:00:01Z|%s|shared-api|repeated service record %zu\n",
            severity_names[level],
            index
        ) > 0);
    }

    assert(fflush(stream) == 0);
    assert(fclose(stream) == 0);
}

static void assert_summary_counts(const log_processor_result_t *result)
{
    size_t expected_severity_counts[LOG_LEVEL_COUNT] = {0};

    for (size_t index = 0; index < UNIQUE_SERVICE_COUNT; index++) {
        expected_severity_counts[index % (size_t)LOG_LEVEL_COUNT]++;
    }

    for (size_t index = 0; index < SHARED_SERVICE_RECORD_COUNT; index++) {
        expected_severity_counts[index % (size_t)LOG_LEVEL_COUNT]++;
    }

    assert(result->lines_read == TOTAL_RECORD_COUNT);
    assert(result->records_accepted == TOTAL_RECORD_COUNT);
    assert(result->records_processed == TOTAL_RECORD_COUNT);
    assert(result->invalid_records == 0U);

    assert(result->aggregate_stats.records_processed == TOTAL_RECORD_COUNT);
    for (size_t level = 0; level < (size_t)LOG_LEVEL_COUNT; level++) {
        assert(
            result->aggregate_stats.severity_counts[level] ==
            expected_severity_counts[level]
        );
    }

    assert(result->service_stats.count == UNIQUE_SERVICE_COUNT + 1U);
    assert(result->service_stats.capacity > 16U);
    assert(
        result->service_stats.count <=
        result->service_stats.capacity - result->service_stats.capacity / 4U
    );
}

static void assert_all_services(const log_service_table_t *table)
{
    const log_service_stats_t *entry = NULL;

    assert(table != NULL);
    assert(table->count == UNIQUE_SERVICE_COUNT + 1U);

    for (size_t index = 0; index < UNIQUE_SERVICE_COUNT; index++) {
        char service_name[32];
        log_level_t expected_level =
            (log_level_t)(index % (size_t)LOG_LEVEL_COUNT);

        int name_length = snprintf(
            service_name,
            sizeof(service_name),
            "service_%05zu",
            index
        );

        assert(name_length > 0);
        assert((size_t)name_length < sizeof(service_name));
        assert(log_service_table_find(
            table,
            service_name,
            &entry
        ) == LOG_STATS_OK);

        assert(entry->records_processed == 1U);
        for (size_t level = 0; level < (size_t)LOG_LEVEL_COUNT; level++) {
            size_t expected = level == (size_t)expected_level ? 1U : 0U;
            assert(entry->severity_counts[level] == expected);
        }
    }

    assert(log_service_table_find(
        table,
        "shared-api",
        &entry
    ) == LOG_STATS_OK);
    assert(entry->records_processed == SHARED_SERVICE_RECORD_COUNT);

    for (size_t level = 0; level < (size_t)LOG_LEVEL_COUNT; level++) {
        assert(
            entry->severity_counts[level] ==
            SHARED_SERVICE_RECORD_COUNT / (size_t)LOG_LEVEL_COUNT
        );
    }
}

int main(void)
{
    char input_path[sizeof("/tmp/logforge-cardinality-XXXXXX")];
    log_processor_result_t sequential_result = {0};
    log_processor_result_t parallel_result = {0};
    log_processor_result_t batched_result = {0};
    log_processor_result_t worker_parsing_result = {0};
    callback_context_t sequential_context;
    callback_context_t parallel_context;
    callback_context_t batched_context;
    callback_context_t worker_parsing_context;

    atomic_init(&sequential_context.callback_count, 0U);
    atomic_init(&parallel_context.callback_count, 0U);
    atomic_init(&batched_context.callback_count, 0U);
    atomic_init(&worker_parsing_context.callback_count, 0U);

    create_high_cardinality_input(input_path, sizeof(input_path));

    assert(log_processor_run_sequential(
        input_path,
        discard_record,
        &sequential_context,
        &sequential_result
    ) == LOG_PROCESSOR_OK);

    assert_summary_counts(&sequential_result);
    assert_all_services(&sequential_result.service_stats);
    assert(atomic_load_explicit(
        &sequential_context.callback_count,
        memory_order_relaxed
    ) == TOTAL_RECORD_COUNT);

    assert(log_processor_run_parallel(
        input_path,
        PARALLEL_WORKER_COUNT,
        PARALLEL_QUEUE_CAPACITY,
        discard_record,
        &parallel_context,
        &parallel_result
    ) == LOG_PROCESSOR_OK);

    assert_summary_counts(&parallel_result);
    assert_all_services(&parallel_result.service_stats);
    assert(atomic_load_explicit(
        &parallel_context.callback_count,
        memory_order_relaxed
    ) == TOTAL_RECORD_COUNT);

    assert(log_processor_run_parallel_batched(
        input_path,
        PARALLEL_WORKER_COUNT,
        PARALLEL_QUEUE_CAPACITY,
        8U,
        discard_record,
        &batched_context,
        &batched_result
    ) == LOG_PROCESSOR_OK);

    assert_summary_counts(&batched_result);
    assert_all_services(&batched_result.service_stats);
    assert(atomic_load_explicit(
        &batched_context.callback_count,
        memory_order_relaxed
    ) == TOTAL_RECORD_COUNT);

    assert(log_processor_run_parallel_batched_parsing(
        input_path,
        PARALLEL_WORKER_COUNT,
        PARALLEL_QUEUE_CAPACITY,
        8U,
        discard_record,
        &worker_parsing_context,
        &worker_parsing_result
    ) == LOG_PROCESSOR_OK);

    assert_summary_counts(&worker_parsing_result);
    assert_all_services(&worker_parsing_result.service_stats);
    assert(atomic_load_explicit(
        &worker_parsing_context.callback_count,
        memory_order_relaxed
    ) == TOTAL_RECORD_COUNT);

    assert(
        parallel_result.aggregate_stats.records_processed ==
        sequential_result.aggregate_stats.records_processed
    );
    assert(
        batched_result.aggregate_stats.records_processed ==
        sequential_result.aggregate_stats.records_processed
    );
    assert(
        worker_parsing_result.aggregate_stats.records_processed ==
        sequential_result.aggregate_stats.records_processed
    );
    for (size_t level = 0; level < (size_t)LOG_LEVEL_COUNT; level++) {
        assert(
            parallel_result.aggregate_stats.severity_counts[level] ==
            sequential_result.aggregate_stats.severity_counts[level]
        );
        assert(
            batched_result.aggregate_stats.severity_counts[level] ==
            sequential_result.aggregate_stats.severity_counts[level]
        );
        assert(
            worker_parsing_result.aggregate_stats.severity_counts[level] ==
            sequential_result.aggregate_stats.severity_counts[level]
        );
    }

    assert(unlink(input_path) == 0);
    log_processor_result_destroy(&sequential_result);
    log_processor_result_destroy(&parallel_result);
    log_processor_result_destroy(&batched_result);
    log_processor_result_destroy(&worker_parsing_result);

    puts(
        "[PASS] High-cardinality sequential, legacy parallel, batched, and "
        "worker-parsed processing (4096 distinct services, 4224 records)"
    );
    puts("All high-cardinality tests passed.");

    return EXIT_SUCCESS;
}
