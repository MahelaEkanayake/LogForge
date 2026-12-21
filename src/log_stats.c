#include "log_stats.h"

#include <stdint.h>

log_stats_status_t log_stats_record(
    log_worker_stats_t *worker_stats,
    const log_record_t *record
)
{
    if (worker_stats == NULL || record == NULL) {
        return LOG_STATS_INVALID_ARGUMENT;
    }

    /* The unsigned conversion also rejects negative enum values. */
    unsigned int level = (unsigned int)record->level;
    if (level >= (unsigned int)LOG_LEVEL_COUNT) {
        return LOG_STATS_INVALID_LEVEL;
    }

    /* Check both counters before changing either one. */
    if (worker_stats->records_processed == SIZE_MAX ||
        worker_stats->severity_counts[level] == SIZE_MAX) {
        return LOG_STATS_OVERFLOW;
    }

    worker_stats->records_processed++;
    worker_stats->severity_counts[level]++;

    return LOG_STATS_OK;
}

log_stats_status_t log_stats_aggregate(
    const log_worker_stats_t *worker_stats,
    size_t worker_count,
    log_aggregate_stats_t *aggregate_out
)
{
    if (aggregate_out == NULL ||
        (worker_count > 0 && worker_stats == NULL)) {
        return LOG_STATS_INVALID_ARGUMENT;
    }

    log_aggregate_stats_t aggregate = {0};

    for (size_t worker = 0; worker < worker_count; worker++) {
        if (worker_stats[worker].records_processed >
            SIZE_MAX - aggregate.records_processed) {
            return LOG_STATS_OVERFLOW;
        }

        aggregate.records_processed +=
            worker_stats[worker].records_processed;

        for (size_t level = 0; level < (size_t)LOG_LEVEL_COUNT; level++) {
            size_t count = worker_stats[worker].severity_counts[level];

            if (count > SIZE_MAX - aggregate.severity_counts[level]) {
                return LOG_STATS_OVERFLOW;
            }

            aggregate.severity_counts[level] += count;
        }
    }

    /* Preserve the caller's output if validation or overflow fails. */
    *aggregate_out = aggregate;
    return LOG_STATS_OK;
}
