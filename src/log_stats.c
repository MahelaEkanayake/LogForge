#include <string.h>
#include <stdint.h>
#include <stdlib.h>

#include "log_stats.h"


/* Initial capacity for a newly created service table. */
#define LOG_SERVICE_TABLE_INITIAL_CAPACITY 16U

/* Maximum desired load factor: 75%. */
#define LOG_SERVICE_TABLE_LOAD_NUMERATOR 3U
#define LOG_SERVICE_TABLE_LOAD_DENOMINATOR 4U


/* ============================================================
 * WORKER STATISTICS
 * ============================================================ */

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


/*
 * Record severity and service statistics transactionally.
 *
 * Check the severity counters first. log_service_table_record() is itself
 * failure-atomic, so once it succeeds the severity increments cannot fail.
 */
log_stats_status_t log_worker_stats_record(
    log_worker_stats_t *worker_stats,
    const log_record_t *record
)
{
    if (worker_stats == NULL || record == NULL ||
        record->service == NULL || record->service[0] == '\0') {
        return LOG_STATS_INVALID_ARGUMENT;
    }

    unsigned int level = (unsigned int)record->level;

    if (level >= (unsigned int)LOG_LEVEL_COUNT) {
        return LOG_STATS_INVALID_LEVEL;
    }

    if (worker_stats->records_processed == SIZE_MAX ||
        worker_stats->severity_counts[level] == SIZE_MAX) {
        return LOG_STATS_OVERFLOW;
    }

    log_stats_status_t status = log_service_table_record(
        &worker_stats->service_stats,
        record->service,
        record
    );

    if (status != LOG_STATS_OK) {
        return status;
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
        (worker_count > 0U && worker_stats == NULL)) {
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

        for (size_t level = 0;
             level < (size_t)LOG_LEVEL_COUNT;
             level++) {

            size_t count =
                worker_stats[worker].severity_counts[level];

            if (count >
                SIZE_MAX - aggregate.severity_counts[level]) {
                return LOG_STATS_OVERFLOW;
            }

            aggregate.severity_counts[level] += count;
        }
    }

    /* Preserve the caller's output if validation or overflow fails. */
    *aggregate_out = aggregate;

    return LOG_STATS_OK;
}


/* ============================================================
 * SERVICE HASHING
 * ============================================================ */

/*
 * Calculate a hash value for a service name.
 *
 * Uses the DJB2 hash algorithm.
 * Arithmetic uses size_t, so unsigned overflow is defined.
 */
log_stats_status_t log_service_hash(
    const char *service_name,
    size_t *hash_out
)
{
    if (service_name == NULL ||
        service_name[0] == '\0' ||
        hash_out == NULL) {
        return LOG_STATS_INVALID_ARGUMENT;
    }

    size_t hash = 5381U;

    const unsigned char *cursor =
        (const unsigned char *)service_name;

    while (*cursor != '\0') {
        hash = hash * 33U + (size_t)*cursor;
        cursor++;
    }

    *hash_out = hash;

    return LOG_STATS_OK;
}


/* ============================================================
 * SERVICE TABLE LOOKUP
 * ============================================================ */

log_stats_status_t log_service_table_find(
    const log_service_table_t *table,
    const char *service_name,
    const log_service_stats_t **entry_out
)
{
    if (table == NULL ||
        service_name == NULL ||
        service_name[0] == '\0' ||
        entry_out == NULL) {
        return LOG_STATS_INVALID_ARGUMENT;
    }

    if (table->count > table->capacity) {
        return LOG_STATS_INVALID_ARGUMENT;
    }

    /*
     * A zero-initialized table is a valid empty table.
     */
    if (table->capacity == 0U) {

        if (table->entries != NULL || table->count != 0U) {
            return LOG_STATS_INVALID_ARGUMENT;
        }

        return LOG_STATS_NOT_FOUND;
    }

    if (table->entries == NULL) {
        return LOG_STATS_INVALID_ARGUMENT;
    }

    size_t hash = 0U;

    log_stats_status_t status =
        log_service_hash(service_name, &hash);

    if (status != LOG_STATS_OK) {
        return status;
    }

    size_t index = hash % table->capacity;

    /*
     * Linear probing.
     *
     * The loop is bounded by capacity to guarantee termination,
     * even when the table is completely full.
     */
    for (size_t probe = 0;
         probe < table->capacity;
         probe++) {

        const log_service_stats_t *entry =
            &table->entries[index];

        /* Empty slot means the service does not exist. */
        if (entry->service_name == NULL) {
            return LOG_STATS_NOT_FOUND;
        }

        /* Compare hashes before comparing full strings. */
        if (entry->hash_value == hash &&
            strcmp(entry->service_name, service_name) == 0) {

            *entry_out = entry;

            return LOG_STATS_OK;
        }

        /* Move to the next slot, wrapping around if necessary. */
        index++;

        if (index == table->capacity) {
            index = 0U;
        }
    }

    return LOG_STATS_NOT_FOUND;
}


/* ============================================================
 * SERVICE TABLE INTERNAL HELPERS
 * ============================================================ */

/*
 * Copy a service name into table-owned memory.
 *
 * Returns NULL if allocation fails.
 */
static char *log_service_name_copy(const char *service_name)
{
    size_t length = strlen(service_name);

    if (length == SIZE_MAX) {
        return NULL;
    }

    char *copy = malloc(length + 1U);

    if (copy == NULL) {
        return NULL;
    }

    memcpy(copy, service_name, length + 1U);

    return copy;
}


/*
 * Calculate the maximum occupied slots allowed by the
 * 75% load-factor threshold.
 *
 * The calculation avoids multiplying capacity directly by 3,
 * which could overflow size_t for very large capacities.
 */
static size_t log_service_table_max_occupancy(size_t capacity)
{
    return (capacity / LOG_SERVICE_TABLE_LOAD_DENOMINATOR) *
               LOG_SERVICE_TABLE_LOAD_NUMERATOR
           +
           ((capacity % LOG_SERVICE_TABLE_LOAD_DENOMINATOR) *
               LOG_SERVICE_TABLE_LOAD_NUMERATOR) /
               LOG_SERVICE_TABLE_LOAD_DENOMINATOR;
}


/*
 * Place an existing entry into an array using linear probing.
 *
 * This function does not allocate or free memory.
 *
 * Ownership of the service_name pointer remains with the caller.
 */
static int log_service_table_place_entry(
    log_service_stats_t *entries,
    size_t capacity,
    const log_service_stats_t *entry
)
{
    if (entries == NULL ||
        capacity == 0U ||
        entry == NULL ||
        entry->service_name == NULL) {
        return 0;
    }

    size_t index = entry->hash_value % capacity;

    for (size_t probe = 0; probe < capacity; probe++) {

        if (entries[index].service_name == NULL) {
            entries[index] = *entry;
            return 1;
        }

        index++;

        if (index == capacity) {
            index = 0U;
        }
    }

    return 0;
}


/* ============================================================
 * SERVICE TABLE RECORDING AND INSERTION
 * ============================================================ */

/*
 * Add a pre-aggregated service entry to a table.
 *
 * Existing counters are checked before any are changed. New entries own a
 * separate service-name copy. Resizing transfers existing name pointers only
 * after the replacement array has been completely constructed.
 */
static log_stats_status_t log_service_table_add_entry(
    log_service_table_t *table,
    const log_service_stats_t *source_entry
)
{
    if (table == NULL || source_entry == NULL ||
        source_entry->service_name == NULL ||
        source_entry->service_name[0] == '\0') {
        return LOG_STATS_INVALID_ARGUMENT;
    }

    if (table->count > table->capacity) {
        return LOG_STATS_INVALID_ARGUMENT;
    }

    if (table->capacity == 0U) {
        if (table->entries != NULL || table->count != 0U) {
            return LOG_STATS_INVALID_ARGUMENT;
        }
    } else if (table->entries == NULL) {
        return LOG_STATS_INVALID_ARGUMENT;
    }

    size_t calculated_hash = 0U;
    log_stats_status_t status = log_service_hash(
        source_entry->service_name,
        &calculated_hash
    );
    if (status != LOG_STATS_OK) {
        return status;
    }
    if (calculated_hash != source_entry->hash_value) {
        return LOG_STATS_INVALID_ARGUMENT;
    }

    size_t empty_index = SIZE_MAX;

    if (table->capacity > 0U) {
        size_t index = calculated_hash % table->capacity;

        for (size_t probe = 0; probe < table->capacity; probe++) {
            log_service_stats_t *entry = &table->entries[index];

            if (entry->service_name == NULL) {
                empty_index = index;
                break;
            }

            if (entry->hash_value == calculated_hash &&
                strcmp(entry->service_name, source_entry->service_name) == 0) {
                if (source_entry->records_processed >
                    SIZE_MAX - entry->records_processed) {
                    return LOG_STATS_OVERFLOW;
                }

                for (size_t level = 0; level < (size_t)LOG_LEVEL_COUNT; level++) {
                    if (source_entry->severity_counts[level] >
                        SIZE_MAX - entry->severity_counts[level]) {
                        return LOG_STATS_OVERFLOW;
                    }
                }

                entry->records_processed += source_entry->records_processed;
                for (size_t level = 0; level < (size_t)LOG_LEVEL_COUNT; level++) {
                    entry->severity_counts[level] +=
                        source_entry->severity_counts[level];
                }
                return LOG_STATS_OK;
            }

            index++;
            if (index == table->capacity) {
                index = 0U;
            }
        }
    }

    if (table->count == SIZE_MAX) {
        return LOG_STATS_OVERFLOW;
    }

    int needs_resize = 0;
    size_t new_capacity = table->capacity;

    if (table->capacity == 0U) {
        needs_resize = 1;
        new_capacity = LOG_SERVICE_TABLE_INITIAL_CAPACITY;
    } else if (table->count >=
                   log_service_table_max_occupancy(table->capacity) ||
               empty_index == SIZE_MAX) {
        needs_resize = 1;
        if (table->capacity > SIZE_MAX / 2U) {
            return LOG_STATS_OVERFLOW;
        }
        new_capacity = table->capacity * 2U;
    }

    if (new_capacity > SIZE_MAX / sizeof(log_service_stats_t)) {
        return LOG_STATS_OVERFLOW;
    }

    char *name_copy = log_service_name_copy(source_entry->service_name);
    if (name_copy == NULL) {
        return LOG_STATS_NO_MEMORY;
    }

    log_service_stats_t new_entry = *source_entry;
    new_entry.service_name = name_copy;

    if (!needs_resize) {
        table->entries[empty_index] = new_entry;
        table->count++;
        return LOG_STATS_OK;
    }

    log_service_stats_t *new_entries =
        calloc(new_capacity, sizeof(log_service_stats_t));
    if (new_entries == NULL) {
        free(name_copy);
        return LOG_STATS_NO_MEMORY;
    }

    size_t moved_entries = 0U;
    if (table->entries != NULL) {
        for (size_t i = 0; i < table->capacity; i++) {
            const log_service_stats_t *old_entry = &table->entries[i];
            if (old_entry->service_name == NULL) {
                continue;
            }
            if (!log_service_table_place_entry(
                    new_entries, new_capacity, old_entry)) {
                free(new_entries);
                free(name_copy);
                return LOG_STATS_INVALID_ARGUMENT;
            }
            moved_entries++;
        }
    }

    if (moved_entries != table->count) {
        free(new_entries);
        free(name_copy);
        return LOG_STATS_INVALID_ARGUMENT;
    }

    if (!log_service_table_place_entry(
            new_entries, new_capacity, &new_entry)) {
        free(new_entries);
        free(name_copy);
        return LOG_STATS_OVERFLOW;
    }

    log_service_stats_t *old_entries = table->entries;
    table->entries = new_entries;
    table->capacity = new_capacity;
    table->count++;
    free(old_entries);

    return LOG_STATS_OK;
}


/* Record one log record against a service. */
log_stats_status_t log_service_table_record(
    log_service_table_t *table,
    const char *service_name,
    const log_record_t *record
)
{
    if (table == NULL || service_name == NULL ||
        service_name[0] == '\0' || record == NULL) {
        return LOG_STATS_INVALID_ARGUMENT;
    }

    unsigned int level = (unsigned int)record->level;
    if (level >= (unsigned int)LOG_LEVEL_COUNT) {
        return LOG_STATS_INVALID_LEVEL;
    }

    size_t hash = 0U;
    log_stats_status_t status = log_service_hash(service_name, &hash);
    if (status != LOG_STATS_OK) {
        return status;
    }

    log_service_stats_t delta = {0};
    delta.service_name = (char *)service_name;
    delta.hash_value = hash;
    delta.records_processed = 1U;
    delta.severity_counts[level] = 1U;

    return log_service_table_add_entry(table, &delta);
}


/*
 * Merge all worker-owned service tables into aggregate_out.
 *
 * On allocation or overflow failure, previously merged entries remain valid
 * in aggregate_out. The caller retains ownership and must destroy it.
 */
log_stats_status_t log_service_table_aggregate(
    const log_worker_stats_t *worker_stats,
    size_t worker_count,
    log_service_table_t *aggregate_out
)
{
    if (aggregate_out == NULL ||
        (worker_count > 0U && worker_stats == NULL)) {
        return LOG_STATS_INVALID_ARGUMENT;
    }

    if (aggregate_out->count > aggregate_out->capacity ||
        (aggregate_out->capacity == 0U &&
         (aggregate_out->entries != NULL || aggregate_out->count != 0U)) ||
        (aggregate_out->capacity > 0U && aggregate_out->entries == NULL)) {
        return LOG_STATS_INVALID_ARGUMENT;
    }

    for (size_t worker = 0; worker < worker_count; worker++) {
        const log_service_table_t *source =
            &worker_stats[worker].service_stats;

        if (source == aggregate_out ||
            source->count > source->capacity ||
            (source->capacity == 0U &&
             (source->entries != NULL || source->count != 0U)) ||
            (source->capacity > 0U && source->entries == NULL)) {
            return LOG_STATS_INVALID_ARGUMENT;
        }

        size_t observed_count = 0U;
        for (size_t slot = 0; slot < source->capacity; slot++) {
            const log_service_stats_t *entry = &source->entries[slot];
            if (entry->service_name == NULL) {
                continue;
            }
            observed_count++;
            log_stats_status_t status =
                log_service_table_add_entry(aggregate_out, entry);
            if (status != LOG_STATS_OK) {
                return status;
            }
        }

        if (observed_count != source->count) {
            return LOG_STATS_INVALID_ARGUMENT;
        }
    }

    return LOG_STATS_OK;
}


/* ============================================================
 * SERVICE TABLE DESTRUCTION
 * ============================================================ */

/*
 * Destroy a service statistics table.
 *
 * Frees every table-owned service name and the entries array.
 * Resets the table to a valid zero-initialized empty state.
 *
 * Passing NULL is safe.
 */
void log_service_table_destroy(log_service_table_t *table)
{
    if (table == NULL) {
        return;
    }

    if (table->entries != NULL) {

        for (size_t i = 0; i < table->capacity; i++) {
            free(table->entries[i].service_name);
        }

        free(table->entries);
    }

    /* Leave the table in a valid zero-initialized state. */
    table->entries = NULL;
    table->capacity = 0U;
    table->count = 0U;
}


static int compare_service_error_ranks(
    const void *left,
    const void *right
)
{
    const log_service_error_rank_t *a = left;
    const log_service_error_rank_t *b = right;

    if (a->error_count > b->error_count) {
        return -1;
    }

    if (a->error_count < b->error_count) {
        return 1;
    }

    return strcmp(
        a->service->service_name,
        b->service->service_name
    );
}

/*
 * Create a ranking of services by ERROR record count.
 *
 * The original service table is never modified.
 * Returned service pointers are borrowed from the original table.
 */
log_stats_status_t log_service_table_rank_errors(
    const log_service_table_t *table,
    size_t limit,
    log_service_error_rank_t **ranked_out,
    size_t *ranked_count_out
)
{
    if (table == NULL ||
        ranked_out == NULL ||
        ranked_count_out == NULL) {
        return LOG_STATS_INVALID_ARGUMENT;
    }

    /*
     * Validate the basic table representation.
     */
    if (table->count > table->capacity ||
        (table->capacity == 0U &&
         (table->entries != NULL || table->count != 0U)) ||
        (table->capacity > 0U && table->entries == NULL)) {
        return LOG_STATS_INVALID_ARGUMENT;
    }

    /*
     * First pass:
     * Validate the number of occupied slots and count services
     * that have at least one ERROR record.
     */
    size_t observed_count = 0U;
    size_t eligible_count = 0U;

    for (size_t slot = 0U; slot < table->capacity; slot++) {
        const log_service_stats_t *entry = &table->entries[slot];

        if (entry->service_name == NULL) {
            continue;
        }

        if (entry->service_name[0] == '\0') {
            return LOG_STATS_INVALID_ARGUMENT;
        }

        observed_count++;

        if (observed_count > table->count) {
            return LOG_STATS_INVALID_ARGUMENT;
        }

        if (entry->severity_counts[LOG_ERROR] > 0U) {
            eligible_count++;
        }
    }

    if (observed_count != table->count) {
        return LOG_STATS_INVALID_ARGUMENT;
    }

    /*
     * Empty results and zero limits require no allocation.
     * Outputs are modified only after successful validation.
     */
    if (limit == 0U || eligible_count == 0U) {
        *ranked_out = NULL;
        *ranked_count_out = 0U;

        return LOG_STATS_OK;
    }

    /*
     * Check allocation-size multiplication for overflow.
     */
    if (eligible_count > SIZE_MAX / sizeof(log_service_error_rank_t)) {
        return LOG_STATS_OVERFLOW;
    }

    /*
     * Allocate space for every eligible service.
     * We sort all eligible services before applying the limit.
     */
    log_service_error_rank_t *ranked =
        malloc(eligible_count * sizeof(*ranked));

    if (ranked == NULL) {
        return LOG_STATS_NO_MEMORY;
    }

    /*
     * Second pass:
     * Populate the ranking array with borrowed service pointers.
     */
    size_t ranked_index = 0U;

    for (size_t slot = 0U; slot < table->capacity; slot++) {
        const log_service_stats_t *entry = &table->entries[slot];

        if (entry->service_name == NULL ||
            entry->severity_counts[LOG_ERROR] == 0U) {
            continue;
        }

        ranked[ranked_index].service = entry;
        ranked[ranked_index].error_count =
            entry->severity_counts[LOG_ERROR];

        ranked_index++;
    }

    /*
     * Sort by descending error count and alphabetical service name.
     */
    qsort(
        ranked,
        eligible_count,
        sizeof(*ranked),
        compare_service_error_ranks
    );

    /*
     * Return no more than the requested number of services.
     */
    size_t result_count =
        limit < eligible_count ? limit : eligible_count;

    *ranked_out = ranked;
    *ranked_count_out = result_count;

    return LOG_STATS_OK;
}
