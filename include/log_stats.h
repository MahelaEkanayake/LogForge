#ifndef LOGFORGE_LOG_STATS_H
#define LOGFORGE_LOG_STATS_H

#include <stddef.h>

#include "log_record.h"

/* Results returned by statistics operations. */
typedef enum {
    LOG_STATS_OK = 0,
    LOG_STATS_INVALID_ARGUMENT,
    LOG_STATS_INVALID_LEVEL,
    LOG_STATS_OVERFLOW,
    LOG_STATS_NOT_FOUND,
    LOG_STATS_NO_MEMORY
} log_stats_status_t;

/*
 * One service's statistics, stored in an open-addressed hash-table slot.
 *
 * service_name:
 *   Heap-owned, NUL-terminated service name. NULL marks an empty slot.
 *   Names are compared byte-for-byte and case-sensitively.
 *
 * hash_value:
 *   Cached hash of service_name, used to avoid strcmp() for most probes.
 *
 * The service-name allocation belongs to the table slot and must be freed
 * when the slot/table is destroyed. Slots are moved during table resizing;
 * ownership of the service_name pointer moves with the slot.
 */
typedef struct {
    char *service_name;
    size_t hash_value;
    size_t records_processed;
    size_t severity_counts[LOG_LEVEL_COUNT];
} log_service_stats_t;

/*
 * Worker-local service statistics table.
 *
 * Representation: open addressing with linear probing.
 * A NULL service_name marks an empty slot.
 *
 * A zero-initialized table is a valid empty table:
 *   entries == NULL, capacity == 0, count == 0.
 *
 * Storage is allocated lazily when the first service is recorded.
 *
 * Once initialized, entries owns an array of capacity slots and each
 * occupied slot owns its service_name allocation.
 *
 * count is the number of occupied slots, not the number of records.
 *
 * The table does not support deletion or tombstones.
 * Service names must be non-NULL and non-empty.
 *
 * The table is intended to be mutated by exactly one worker at a time.
 * It has no internal synchronization.
 */
typedef struct {
    log_service_stats_t *entries;
    size_t capacity;
    size_t count;
} log_service_table_t;

/*
 * Statistics owned by one worker.
 *
 * Includes severity totals and a service table owned exclusively by this
 * worker. During parallel processing, only the corresponding worker may
 * modify this structure. It may be read by aggregators after all workers
 * have terminated. Destroy service_stats before releasing the containing
 * worker array.
 */
typedef struct {
    size_t records_processed;
    size_t severity_counts[LOG_LEVEL_COUNT];
    log_service_table_t service_stats;
} log_worker_stats_t;

/* Combined severity statistics from all workers. */
typedef struct {
    size_t records_processed;
    size_t severity_counts[LOG_LEVEL_COUNT];
} log_aggregate_stats_t;

/*
 * Record one processed log record in a worker-owned statistics structure.
 *
 * The caller must provide exclusive access to worker_stats.
 */
log_stats_status_t log_stats_record(
    log_worker_stats_t *worker_stats,
    const log_record_t *record
);

/*
 * Record severity and service statistics as one logical operation.
 *
 * Severity counters are changed only if service-table recording succeeds.
 * The caller must provide exclusive access to worker_stats.
 */
log_stats_status_t log_worker_stats_record(
    log_worker_stats_t *worker_stats,
    const log_record_t *record
);

/*
 * Combine statistics from worker_count workers.
 *
 * A zero worker_count is valid and produces an all-zero aggregate;
 * worker_stats may be NULL in this case.
 *
 * aggregate_out is changed only on success.
 * Call this only after all workers have terminated.
 */
log_stats_status_t log_stats_aggregate(
    const log_worker_stats_t *worker_stats,
    size_t worker_count,
    log_aggregate_stats_t *aggregate_out
);

/*
 * One service's position in an error-count ranking.
 *
 * service:
 *   Borrowed pointer to an entry in the original service table.
 *
 * error_count:
 *   Snapshot of the service's LOG_ERROR count when ranking was created.
 */
typedef struct {
    const log_service_stats_t *service;
    size_t error_count;
} log_service_error_rank_t;

/*
 * Calculate a deterministic hash value for a service name.
 *
 * Uses the DJB2 hash algorithm.
 * Rejects NULL and empty names.
 * hash_out is modified only on success.
 */
log_stats_status_t log_service_hash(
    const char *service_name,
    size_t *hash_out
);

/*
 * Find an existing service in the hash table.
 *
 * Returns LOG_STATS_OK when found or LOG_STATS_NOT_FOUND otherwise.
 *
 * entry_out is updated only when the service is found.
 * The function does not allocate memory or modify the table.
 *
 * The returned pointer is borrowed from the table. It must not be freed
 * by the caller and may become invalid after table resizing or destruction.
 */
log_stats_status_t log_service_table_find(
    const log_service_table_t *table,
    const char *service_name,
    const log_service_stats_t **entry_out
);

/*
 * Create a ranking of services by ERROR record count.
 *
 * Ordering:
 *   1. Descending error count.
 *   2. strcmp() ascending service name for ties.
 *
 * Services with zero ERROR records are excluded.
 *
 * At most limit entries are returned.
 *
 * ranked_out:
 *   Receives a heap-allocated array owned by the caller.
 *
 * ranked_count_out:
 *   Receives the number of returned entries.
 *
 * Ownership:
 *   The caller must free the returned array.
 *   Individual service pointers are borrowed from table.
 *   The table must remain alive and unchanged while the ranking is used.
 *
 * Empty results and limit == 0 are successful.
 * In these cases, ranked_out receives NULL and ranked_count_out receives 0.
 *
 * Output parameters are modified only on success.
 */
log_stats_status_t log_service_table_rank_errors(
    const log_service_table_t *table,
    size_t limit,
    log_service_error_rank_t **ranked_out,
    size_t *ranked_count_out
);

/*
 * Record one log record against a service.
 *
 * If the service already exists, its statistics are updated.
 * Otherwise, a new service entry is created.
 *
 * The table grows automatically when its load factor reaches the
 * implementation-defined threshold.
 *
 * The service name is copied into table-owned memory. The caller retains
 * ownership of the original service_name string.
 *
 * On failure, existing table contents and statistics remain unchanged.
 *
 * The caller must provide exclusive access to the table.
 */
log_stats_status_t log_service_table_record(
    log_service_table_t *table,
    const char *service_name,
    const log_record_t *record
);

/*
 * Merge service statistics from all workers into aggregate_out.
 *
 * aggregate_out must be a valid table (normally zero-initialized). Entries
 * are merged in worker order. If an error occurs, the output remains a valid
 * table containing all entries merged before the failure; callers must still
 * destroy it. Source worker tables are not modified.
 */
log_stats_status_t log_service_table_aggregate(
    const log_worker_stats_t *worker_stats,
    size_t worker_count,
    log_service_table_t *aggregate_out
);

/*
 * Destroy a service statistics table.
 *
 * Frees every table-owned service name and the entries array.
 * Resets the table to a valid zero-initialized empty state.
 *
 * Passing NULL is safe.
 */
void log_service_table_destroy(
    log_service_table_t *table
);

#endif /* LOGFORGE_LOG_STATS_H */