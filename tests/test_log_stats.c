#include <assert.h>
#include <stdint.h>
#include <stdio.h>

#include "log_stats.h"

static int aggregate_equal(
    const log_aggregate_stats_t *left,
    const log_aggregate_stats_t *right
)
{
    if (left->records_processed != right->records_processed) {
        return 0;
    }

    for (size_t level = 0; level < (size_t)LOG_LEVEL_COUNT; level++) {
        if (left->severity_counts[level] != right->severity_counts[level]) {
            return 0;
        }
    }

    return 1;
}

static void test_record_all_severities(void)
{
    log_worker_stats_t stats = {0};

    for (int level = 0; level < (int)LOG_LEVEL_COUNT; level++) {
        log_record_t record = {0};
        record.level = (log_level_t)level;

        assert(log_stats_record(&stats, &record) == LOG_STATS_OK);
        assert(stats.records_processed == (size_t)level + 1);
        assert(stats.severity_counts[level] == 1);
    }

    for (size_t level = 0; level < (size_t)LOG_LEVEL_COUNT; level++) {
        assert(stats.severity_counts[level] == 1);
    }

    puts("[PASS] Record statistics for every severity");
}

static void test_record_invalid_arguments_and_levels(void)
{
    log_worker_stats_t stats = {0};
    log_record_t record = {0};
    log_worker_stats_t before = stats;

    assert(log_stats_record(NULL, &record) == LOG_STATS_INVALID_ARGUMENT);
    assert(log_stats_record(&stats, NULL) == LOG_STATS_INVALID_ARGUMENT);

    record.level = (log_level_t)-1;
    assert(log_stats_record(&stats, &record) == LOG_STATS_INVALID_LEVEL);

    record.level = LOG_LEVEL_COUNT;
    assert(log_stats_record(&stats, &record) == LOG_STATS_INVALID_LEVEL);

    assert(stats.records_processed == before.records_processed);
    for (size_t level = 0; level < (size_t)LOG_LEVEL_COUNT; level++) {
        assert(stats.severity_counts[level] == before.severity_counts[level]);
    }

    puts("[PASS] Invalid arguments and severity values are rejected");
}

static void test_record_overflow_is_transactional(void)
{
    log_worker_stats_t stats = {0};
    log_record_t record = {0};

    record.level = LOG_INFO;
    stats.records_processed = SIZE_MAX;
    stats.severity_counts[LOG_INFO] = 7;

    assert(log_stats_record(&stats, &record) == LOG_STATS_OVERFLOW);
    assert(stats.records_processed == SIZE_MAX);
    assert(stats.severity_counts[LOG_INFO] == 7);

    stats.records_processed = 7;
    stats.severity_counts[LOG_INFO] = SIZE_MAX;

    assert(log_stats_record(&stats, &record) == LOG_STATS_OVERFLOW);
    assert(stats.records_processed == 7);
    assert(stats.severity_counts[LOG_INFO] == SIZE_MAX);

    puts("[PASS] Counter overflow does not partially modify worker statistics");
}

static void test_aggregate_multiple_workers(void)
{
    const log_worker_stats_t workers[] = {
        {
            .records_processed = 3,
            .severity_counts = {1, 1, 0, 1}
        },
        {
            .records_processed = 4,
            .severity_counts = {0, 2, 1, 1}
        }
    };

    log_aggregate_stats_t aggregate = {0};

    assert(log_stats_aggregate(
        workers,
        sizeof(workers) / sizeof(workers[0]),
        &aggregate
    ) == LOG_STATS_OK);

    assert(aggregate.records_processed == 7);
    assert(aggregate.severity_counts[LOG_DEBUG] == 1);
    assert(aggregate.severity_counts[LOG_INFO] == 3);
    assert(aggregate.severity_counts[LOG_WARNING] == 1);
    assert(aggregate.severity_counts[LOG_ERROR] == 2);

    puts("[PASS] Aggregate statistics from multiple workers");
}

static void test_aggregate_zero_workers(void)
{
    log_aggregate_stats_t aggregate = {
        .records_processed = 99,
        .severity_counts = {99, 99, 99, 99}
    };

    assert(log_stats_aggregate(NULL, 0, &aggregate) == LOG_STATS_OK);
    assert(aggregate.records_processed == 0);

    for (size_t level = 0; level < (size_t)LOG_LEVEL_COUNT; level++) {
        assert(aggregate.severity_counts[level] == 0);
    }

    puts("[PASS] Zero-worker aggregation produces zero statistics");
}

static void test_aggregate_invalid_arguments(void)
{
    const log_worker_stats_t worker = {0};
    log_aggregate_stats_t aggregate = {
        .records_processed = 17,
        .severity_counts = {1, 2, 3, 4}
    };
    const log_aggregate_stats_t before = aggregate;

    assert(log_stats_aggregate(NULL, 1, &aggregate) ==
           LOG_STATS_INVALID_ARGUMENT);
    assert(log_stats_aggregate(&worker, 1, NULL) ==
           LOG_STATS_INVALID_ARGUMENT);
    assert(aggregate_equal(&aggregate, &before));

    puts("[PASS] Aggregation rejects invalid arguments without changing output");
}

static void test_aggregate_overflow_preserves_output(void)
{
    const log_worker_stats_t workers[] = {
        {
            .records_processed = SIZE_MAX,
            .severity_counts = {0, 0, 0, 0}
        },
        {
            .records_processed = 1,
            .severity_counts = {0, 0, 0, 0}
        }
    };

    log_aggregate_stats_t aggregate = {
        .records_processed = 123,
        .severity_counts = {4, 3, 2, 1}
    };
    const log_aggregate_stats_t before = aggregate;

    assert(log_stats_aggregate(workers, 2, &aggregate) == LOG_STATS_OVERFLOW);
    assert(aggregate_equal(&aggregate, &before));

    puts("[PASS] Aggregate record-count overflow preserves output");
}

static void test_aggregate_severity_overflow_preserves_output(void)
{
    const log_worker_stats_t workers[] = {
        {
            .records_processed = 0,
            .severity_counts = {0, SIZE_MAX, 0, 0}
        },
        {
            .records_processed = 0,
            .severity_counts = {0, 1, 0, 0}
        }
    };

    log_aggregate_stats_t aggregate = {
        .records_processed = 123,
        .severity_counts = {4, 3, 2, 1}
    };
    const log_aggregate_stats_t before = aggregate;

    assert(log_stats_aggregate(workers, 2, &aggregate) == LOG_STATS_OVERFLOW);
    assert(aggregate_equal(&aggregate, &before));

    puts("[PASS] Aggregate severity-count overflow preserves output");
}


static void test_worker_record_updates_severity_and_service_atomically(void)
{
    log_worker_stats_t stats = {0};
    log_record_t record = {
        .timestamp = "2026-12-21T10:00:00",
        .level = LOG_ERROR,
        .service = "database",
        .message = "connection failed"
    };

    assert(log_worker_stats_record(&stats, &record) == LOG_STATS_OK);
    assert(stats.records_processed == 1U);
    assert(stats.severity_counts[LOG_ERROR] == 1U);
    assert(stats.service_stats.count == 1U);

    const log_service_stats_t *service = NULL;
    assert(log_service_table_find(
        &stats.service_stats, "database", &service
    ) == LOG_STATS_OK);
    assert(service->records_processed == 1U);
    assert(service->severity_counts[LOG_ERROR] == 1U);

    log_worker_stats_t overflow_stats = {0};
    overflow_stats.records_processed = 7U;
    overflow_stats.severity_counts[LOG_INFO] = SIZE_MAX;
    record.level = LOG_INFO;

    assert(log_worker_stats_record(
        &overflow_stats, &record
    ) == LOG_STATS_OVERFLOW);
    assert(overflow_stats.records_processed == 7U);
    assert(overflow_stats.severity_counts[LOG_INFO] == SIZE_MAX);
    assert(overflow_stats.service_stats.count == 0U);

    log_service_table_destroy(&stats.service_stats);
    log_service_table_destroy(&overflow_stats.service_stats);

    puts("[PASS] Worker recording updates service and severity statistics atomically");
}


static void test_aggregate_worker_service_tables(void)
{
    log_worker_stats_t workers[2] = {0};
    log_record_t record = {
        .timestamp = "2026-12-21T10:00:00",
        .level = LOG_INFO,
        .service = "api",
        .message = "request"
    };

    assert(log_worker_stats_record(&workers[0], &record) == LOG_STATS_OK);
    assert(log_worker_stats_record(&workers[0], &record) == LOG_STATS_OK);

    record.level = LOG_ERROR;
    assert(log_worker_stats_record(&workers[1], &record) == LOG_STATS_OK);

    record.service = "database";
    record.level = LOG_WARNING;
    assert(log_worker_stats_record(&workers[1], &record) == LOG_STATS_OK);

    log_service_table_t aggregate = {0};
    assert(log_service_table_aggregate(workers, 2U, &aggregate) == LOG_STATS_OK);
    assert(aggregate.count == 2U);

    const log_service_stats_t *service = NULL;
    assert(log_service_table_find(&aggregate, "api", &service) == LOG_STATS_OK);
    assert(service->records_processed == 3U);
    assert(service->severity_counts[LOG_INFO] == 2U);
    assert(service->severity_counts[LOG_ERROR] == 1U);

    assert(log_service_table_find(
        &aggregate, "database", &service
    ) == LOG_STATS_OK);
    assert(service->records_processed == 1U);
    assert(service->severity_counts[LOG_WARNING] == 1U);

    log_service_table_destroy(&workers[0].service_stats);
    log_service_table_destroy(&workers[1].service_stats);
    log_service_table_destroy(&aggregate);

    puts("[PASS] Service aggregation merges duplicate and distinct worker services");
}


static void test_service_table_aggregate_overflow_preserves_destination(void)
{
    log_worker_stats_t worker = {0};
    log_record_t record = {
        .timestamp = "2026-12-21T10:00:00",
        .level = LOG_INFO,
        .service = "api",
        .message = "request"
    };

    assert(log_worker_stats_record(&worker, &record) == LOG_STATS_OK);

    log_service_table_t aggregate = {0};
    assert(log_service_table_record(
        &aggregate, "api", &record
    ) == LOG_STATS_OK);

    const log_service_stats_t *found_const = NULL;
    assert(log_service_table_find(
        &aggregate, "api", &found_const
    ) == LOG_STATS_OK);

    log_service_stats_t *found =
        (log_service_stats_t *)(uintptr_t)found_const;
    found->records_processed = SIZE_MAX;
    found->severity_counts[LOG_INFO] = 9U;

    assert(log_service_table_aggregate(
        &worker, 1U, &aggregate
    ) == LOG_STATS_OVERFLOW);

    assert(found->records_processed == SIZE_MAX);
    assert(found->severity_counts[LOG_INFO] == 9U);
    assert(aggregate.count == 1U);

    log_service_table_destroy(&worker.service_stats);
    log_service_table_destroy(&aggregate);

    puts("[PASS] Service aggregation overflow preserves destination statistics");
}


int main(void)
{
    test_record_all_severities();
    test_record_invalid_arguments_and_levels();
    test_record_overflow_is_transactional();
    test_aggregate_multiple_workers();
    test_aggregate_zero_workers();
    test_aggregate_invalid_arguments();
    test_aggregate_overflow_preserves_output();
    test_aggregate_severity_overflow_preserves_output();
    test_worker_record_updates_severity_and_service_atomically();
    test_aggregate_worker_service_tables();
    test_service_table_aggregate_overflow_preserves_destination();

    puts("\nAll log statistics tests passed.");
    return 0;
}
