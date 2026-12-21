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

    puts("\nAll log statistics tests passed.");
    return 0;
}
