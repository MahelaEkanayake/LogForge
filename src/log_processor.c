#include <stdatomic.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>

#include "log_processor.h"
#include "log_reader.h"
#include "log_task.h"
#include "worker_pool.h"


/*
 * State shared by the worker callbacks.
 *
 * The callback and user context remain valid until all workers
 * have terminated and worker_pool_shutdown() has completed.
 */
typedef struct {
    log_processor_callback_fn process_fn;
    void *user_context;
    log_worker_stats_t *worker_stats;
    size_t worker_count;
    atomic_size_t records_processed;
    atomic_int statistics_status;
} parallel_processor_context_t;


/* Convert reader errors into processor errors. */
static log_processor_status_t map_reader_open_status(
    log_reader_status_t status
)
{
    switch (status) {
        case LOG_READER_INVALID_ARGUMENT:
            return LOG_PROCESSOR_INVALID_ARGUMENT;

        case LOG_READER_OPEN_FAILED:
            return LOG_PROCESSOR_OPEN_FAILED;

        case LOG_READER_NO_MEMORY:
            return LOG_PROCESSOR_NO_MEMORY;

        default:
            return LOG_PROCESSOR_READER_ERROR;
    }
}


/* Convert worker-pool errors into processor errors. */
static log_processor_status_t map_worker_pool_status(
    worker_pool_status_t status
)
{
    switch (status) {
        case WORKER_POOL_OK:
            return LOG_PROCESSOR_OK;

        case WORKER_POOL_INVALID_ARGUMENT:
            return LOG_PROCESSOR_INVALID_ARGUMENT;

        case WORKER_POOL_NO_MEMORY:
            return LOG_PROCESSOR_NO_MEMORY;

        default:
            return LOG_PROCESSOR_WORKER_POOL_ERROR;
    }
}


/* Statistics errors are distinct from reader and worker-pool failures. */
static log_processor_status_t map_stats_status(log_stats_status_t status)
{
    switch (status) {
        case LOG_STATS_OK:
            return LOG_PROCESSOR_OK;
        case LOG_STATS_NO_MEMORY:
            return LOG_PROCESSOR_NO_MEMORY;
        default:
            return LOG_PROCESSOR_STATS_ERROR;
    }
}


void log_processor_result_destroy(log_processor_result_t *result)
{
    if (result == NULL) {
        return;
    }

    log_service_table_destroy(&result->service_stats);
    *result = (log_processor_result_t){0};
}


static void destroy_worker_service_tables(
    log_worker_stats_t *worker_stats,
    size_t worker_count
)
{
    if (worker_stats == NULL) {
        return;
    }

    for (size_t worker = 0; worker < worker_count; worker++) {
        log_service_table_destroy(&worker_stats[worker].service_stats);
    }
}


/*
 * The processor callback context is stack-allocated. Never return while a
 * worker might still be using it. The worker pool supports retrying shutdown
 * after a join/cleanup failure, so make a bounded retry before failing fast.
 *
 * A successful destroy proves that the pool reached a state in which every
 * created worker has been joined (or that the pool was never started).
 */
#define LOG_PROCESSOR_POOL_CLEANUP_ATTEMPTS 2U

static worker_pool_status_t shutdown_and_destroy_pool(
    worker_pool_t **pool_in_out
)
{
    if (pool_in_out == NULL || *pool_in_out == NULL) {
        return WORKER_POOL_INVALID_ARGUMENT;
    }

    worker_pool_status_t shutdown_status = WORKER_POOL_SYNC_ERROR;

    for (size_t attempt = 0;
         attempt < LOG_PROCESSOR_POOL_CLEANUP_ATTEMPTS;
         ++attempt) {

        shutdown_status = worker_pool_shutdown(*pool_in_out);

        worker_pool_status_t destroy_status =
            worker_pool_destroy(*pool_in_out);

        if (destroy_status == WORKER_POOL_OK) {
            *pool_in_out = NULL;
            return shutdown_status;
        }
    }

    fprintf(
        stderr,
        "LogForge: unable to safely shut down worker pool. "
        "Terminating to protect callback context lifetime.\n"
    );
    abort();
}


/*
 * Sequential processing.
 *
 * The processing engine owns the reader.
 * Each returned task is owned by this function until destroyed.
 */
log_processor_status_t log_processor_run_sequential(
    const char *path,
    log_processor_callback_fn process_fn,
    void *context,
    log_processor_result_t *result_out
)
{
    if (result_out == NULL) {
        return LOG_PROCESSOR_INVALID_ARGUMENT;
    }

    *result_out = (log_processor_result_t){0};

    if (path == NULL || path[0] == '\0' || process_fn == NULL) {
        return LOG_PROCESSOR_INVALID_ARGUMENT;
    }

    log_worker_stats_t worker_stats = {0};
    log_reader_t *reader = NULL;

    log_reader_status_t reader_status =
        log_reader_open(path, &reader);

    if (reader_status != LOG_READER_OK) {
        return map_reader_open_status(reader_status);
    }

    log_processor_status_t processing_status = LOG_PROCESSOR_OK;

    for (;;) {
        log_task_t *task = NULL;

        reader_status = log_reader_next(reader, &task);
        result_out->lines_read = log_reader_line_number(reader);

        switch (reader_status) {
            case LOG_READER_OK: {
                if (task == NULL) {
                    processing_status = LOG_PROCESSOR_READER_ERROR;
                    goto sequential_finished;
                }

                result_out->records_accepted++;

                process_fn(&task->record, 0, context);
                result_out->records_processed++;

                log_stats_status_t stats_status =
                    log_worker_stats_record(&worker_stats, &task->record);

                destroy_log_task(task);
                task = NULL;

                if (stats_status != LOG_STATS_OK) {
                    processing_status = map_stats_status(stats_status);
                    goto sequential_finished;
                }

                break;
            }

            case LOG_READER_INVALID_RECORD:
                result_out->invalid_records++;
                break;

            case LOG_READER_EOF:
                goto sequential_finished;

            case LOG_READER_NO_MEMORY:
                processing_status = LOG_PROCESSOR_NO_MEMORY;
                goto sequential_finished;

            case LOG_READER_IO_ERROR:
                processing_status = LOG_PROCESSOR_IO_ERROR;
                goto sequential_finished;

            default:
                destroy_log_task(task);
                processing_status = LOG_PROCESSOR_READER_ERROR;
                goto sequential_finished;
        }
    }

sequential_finished:
    log_reader_close(reader);

    log_stats_status_t aggregate_status = log_stats_aggregate(
        &worker_stats,
        1,
        &result_out->aggregate_stats
    );

    /* Transfer the worker-owned table into the caller-owned result. */
    result_out->service_stats = worker_stats.service_stats;
    worker_stats.service_stats = (log_service_table_t){0};

    if (aggregate_status != LOG_STATS_OK &&
        processing_status == LOG_PROCESSOR_OK) {
        processing_status = map_stats_status(aggregate_status);
    }

    return processing_status;
}

/*
 * Adapter between the worker-pool callback interface and the
 * public log-processor callback interface.
 *
 * The worker owns the task. This function only borrows it.
 */
static void process_task_on_worker(
    log_task_t *task,
    size_t worker_id,
    void *context
)
{
    parallel_processor_context_t *processor_context = context;

    processor_context->process_fn(
        &task->record,
        worker_id,
        processor_context->user_context
    );

    /* The application callback has returned, so this record is processed. */
    atomic_fetch_add_explicit(
        &processor_context->records_processed,
        1,
        memory_order_relaxed
    );

    /*
     * Worker IDs are stable for the lifetime of the pool. Each worker writes
     * only to its own statistics slot; no statistics mutex is needed here.
     */
    log_stats_status_t stats_status;

    if (worker_id >= processor_context->worker_count) {
        stats_status = LOG_STATS_INVALID_ARGUMENT;
    } else {
        stats_status = log_worker_stats_record(
            &processor_context->worker_stats[worker_id],
            &task->record
        );
    }

    if (stats_status != LOG_STATS_OK) {
        atomic_store_explicit(
            &processor_context->statistics_status,
            (int)stats_status,
            memory_order_relaxed
        );
    }
}

/*
 * Parallel processing using the M4 worker pool.
 *
 * The calling thread acts as the producer.
 * Worker threads consume and process submitted tasks.
 */
log_processor_status_t log_processor_run_parallel(
    const char *path,
    size_t worker_count,
    size_t queue_capacity,
    log_processor_callback_fn process_fn,
    void *context,
    log_processor_result_t *result_out
)
{
    if (result_out == NULL) {
        return LOG_PROCESSOR_INVALID_ARGUMENT;
    }

    *result_out = (log_processor_result_t){0};

    if (path == NULL || path[0] == '\0' ||
        worker_count == 0 || queue_capacity == 0 ||
        process_fn == NULL) {
        return LOG_PROCESSOR_INVALID_ARGUMENT;
    }

    /*
     * Initialize shared callback state.
     *
     * This object remains alive until worker shutdown and joining
     * have completed.
     */
    parallel_processor_context_t processor_context = {
        .process_fn = process_fn,
        .user_context = context,
        .worker_stats = NULL,
        .worker_count = worker_count
    };

    atomic_init(&processor_context.records_processed, 0);
    atomic_init(&processor_context.statistics_status, LOG_STATS_OK);

    /*
     * Open the input file.
     */
    log_reader_t *reader = NULL;

    log_reader_status_t reader_status =
        log_reader_open(path, &reader);

    if (reader_status != LOG_READER_OK) {
        return map_reader_open_status(reader_status);
    }

    /*
     * Create the worker pool.
     */
    worker_pool_t *pool = NULL;

    worker_pool_status_t pool_status =
        worker_pool_create(
            worker_count,
            queue_capacity,
            process_task_on_worker,
            &processor_context,
            &pool
        );

    if (pool_status != WORKER_POOL_OK) {
        log_reader_close(reader);
        return map_worker_pool_status(pool_status);
    }

    /*
     * Allocate one independent statistics object per worker. This allocation
     * occurs after worker_pool_create() so its failure cannot shift the
     * existing worker-pool allocation fault-injection points.
     */
    processor_context.worker_stats = calloc(
        worker_count,
        sizeof(*processor_context.worker_stats)
    );

    if (processor_context.worker_stats == NULL) {
        log_reader_close(reader);

        worker_pool_status_t cleanup_status =
            shutdown_and_destroy_pool(&pool);

        if (cleanup_status != WORKER_POOL_OK) {
            return LOG_PROCESSOR_WORKER_POOL_ERROR;
        }

        return LOG_PROCESSOR_NO_MEMORY;
    }

    /*
     * Start the worker threads.
     */
    pool_status = worker_pool_start(pool);

    if (pool_status != WORKER_POOL_OK) {

        log_reader_close(reader);

        worker_pool_status_t cleanup_status =
            shutdown_and_destroy_pool(&pool);

        destroy_worker_service_tables(
            processor_context.worker_stats,
            worker_count
        );
        free(processor_context.worker_stats);
        processor_context.worker_stats = NULL;

        if (cleanup_status != WORKER_POOL_OK) {
            return LOG_PROCESSOR_WORKER_POOL_ERROR;
        }

        return map_worker_pool_status(pool_status);
    }

    log_processor_status_t processing_status = LOG_PROCESSOR_OK;

    /*
     * Producer loop.
     *
     * The calling thread reads records and submits valid tasks.
     */
    for (;;) {
        log_task_t *task = NULL;

        reader_status = log_reader_next(reader, &task);

        result_out->lines_read =
            log_reader_line_number(reader);

        switch (reader_status) {

            case LOG_READER_OK:

                if (task == NULL) {
                    processing_status =
                        LOG_PROCESSOR_READER_ERROR;

                    goto processing_finished;
                }

                /*
                 * Attempt to transfer task ownership to the pool.
                 */
                pool_status = worker_pool_submit(pool, task);

                if (pool_status != WORKER_POOL_OK) {

                    /*
                     * Submission failed, so ownership remains
                     * with the producer.
                     */
                    destroy_log_task(task);

                    processing_status =
                        map_worker_pool_status(pool_status);

                    goto processing_finished;
                }

                /*
                 * Ownership has transferred to the worker pool.
                 */
                result_out->records_accepted++;

                break;


            case LOG_READER_INVALID_RECORD:

                result_out->invalid_records++;

                break;


            case LOG_READER_EOF:

                goto processing_finished;


            case LOG_READER_NO_MEMORY:

                processing_status = LOG_PROCESSOR_NO_MEMORY;

                goto processing_finished;


            case LOG_READER_IO_ERROR:

                processing_status = LOG_PROCESSOR_IO_ERROR;

                goto processing_finished;


            default:

                destroy_log_task(task);

                processing_status = LOG_PROCESSOR_READER_ERROR;

                goto processing_finished;
        }
    }


processing_finished:

    /*
     * Stop the producer first.
     */
    log_reader_close(reader);

    /*
     * Close the queue and wait for all accepted tasks to finish.
     *
     * This is essential: processor_context and the caller's context
     * must remain valid until every worker has terminated.
     */
    worker_pool_status_t shutdown_status =
        shutdown_and_destroy_pool(&pool);

    /*
     * Successful pool destruction proves that all created workers have
     * terminated. It is now safe to read the final completion counter.
     */
    result_out->records_processed =
        atomic_load_explicit(
            &processor_context.records_processed,
            memory_order_relaxed
        );

    int worker_stats_status = atomic_load_explicit(
        &processor_context.statistics_status,
        memory_order_relaxed
    );

    log_stats_status_t aggregate_status = log_stats_aggregate(
        processor_context.worker_stats,
        worker_count,
        &result_out->aggregate_stats
    );

    log_stats_status_t service_aggregate_status =
        log_service_table_aggregate(
            processor_context.worker_stats,
            worker_count,
            &result_out->service_stats
        );

    destroy_worker_service_tables(
        processor_context.worker_stats,
        worker_count
    );
    free(processor_context.worker_stats);
    processor_context.worker_stats = NULL;

    /*
     * Preserve producer-side processing errors before later statistics or
     * shutdown errors. This follows the existing processor error-priority
     * contract and still returns all statistics accumulated before failure.
     */
    if (processing_status != LOG_PROCESSOR_OK) {
        return processing_status;
    }

    if (worker_stats_status != LOG_STATS_OK) {
        return map_stats_status((log_stats_status_t)worker_stats_status);
    }

    if (aggregate_status != LOG_STATS_OK) {
        return map_stats_status(aggregate_status);
    }

    if (service_aggregate_status != LOG_STATS_OK) {
        return map_stats_status(service_aggregate_status);
    }

    if (shutdown_status != WORKER_POOL_OK) {
        return LOG_PROCESSOR_WORKER_POOL_ERROR;
    }

    return LOG_PROCESSOR_OK;
}
