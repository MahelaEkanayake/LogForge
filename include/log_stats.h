#ifndef LOGFORGE_LOG_STATS_H
#define LOGFORGE_LOG_STATS_H

#include <stddef.h>

#include "log_record.h"

/* Results returned by statistics operations. */
typedef enum {
    LOG_STATS_OK = 0,
    LOG_STATS_INVALID_ARGUMENT,
    LOG_STATS_INVALID_LEVEL,
    LOG_STATS_OVERFLOW
} log_stats_status_t;

/*
 * Statistics owned by one worker.
 *
 * During parallel processing, only the corresponding worker may modify
 * this structure. It may be read by the aggregator after all workers have
 * terminated.
 */
typedef struct {
    size_t records_processed;
    size_t severity_counts[LOG_LEVEL_COUNT];
} log_worker_stats_t;

/* Combined statistics from all workers. */
typedef struct {
    size_t records_processed;
    size_t severity_counts[LOG_LEVEL_COUNT];
} log_aggregate_stats_t;

/*
 * Record one processed log record in a worker-owned statistics structure.
 * The caller must provide exclusive access to worker_stats.
 */
log_stats_status_t log_stats_record(
    log_worker_stats_t *worker_stats,
    const log_record_t *record
);

/*
 * Combine statistics from worker_count workers.
 *
 * A zero worker_count is valid and produces an all-zero aggregate; in this
 * case worker_stats may be NULL. aggregate_out is changed only on success.
 * Call this only after all workers have terminated.
 */
log_stats_status_t log_stats_aggregate(
    const log_worker_stats_t *worker_stats,
    size_t worker_count,
    log_aggregate_stats_t *aggregate_out
);

#endif /* LOGFORGE_LOG_STATS_H */
