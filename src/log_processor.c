#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdio.h>
#include <stdlib.h>

#include "log_processor.h"
#include "log_reader.h"
#include "log_task.h"
#include "log_task_pool.h"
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
    log_task_pool_t *task_pool;
    size_t worker_count;
    atomic_size_t records_processed;
    atomic_size_t records_accepted;
    atomic_size_t invalid_records;
    atomic_int task_parse_status;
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


/* Convert reusable task-pool errors into processor errors. */
static log_processor_status_t map_task_pool_status(log_task_pool_status_t status)
{
    switch (status) {
        case LOG_TASK_POOL_OK:
            return LOG_PROCESSOR_OK;
        case LOG_TASK_POOL_INVALID_ARGUMENT:
            return LOG_PROCESSOR_INVALID_ARGUMENT;
        case LOG_TASK_POOL_NO_MEMORY:
            return LOG_PROCESSOR_NO_MEMORY;
        case LOG_TASK_POOL_BUSY:
        case LOG_TASK_POOL_SYNC_ERROR:
        default:
            return LOG_PROCESSOR_WORKER_POOL_ERROR;
    }
}

/*
 * Custom worker-pool release adapter. A successful return transfers every
 * task back to the reusable pool; a failure preserves the complete batch.
 */
static worker_pool_status_t release_task_batch_to_pool(
    log_task_t *const *tasks,
    size_t task_count,
    void *context
)
{
    parallel_processor_context_t *processor_context = context;

    if (processor_context == NULL || processor_context->task_pool == NULL) {
        return WORKER_POOL_INVALID_ARGUMENT;
    }

    log_task_pool_status_t status = log_task_pool_release_batch(
        processor_context->task_pool,
        tasks,
        task_count
    );

    switch (status) {
        case LOG_TASK_POOL_OK:
            return WORKER_POOL_OK;
        case LOG_TASK_POOL_INVALID_ARGUMENT:
            return WORKER_POOL_INVALID_ARGUMENT;
        case LOG_TASK_POOL_NO_MEMORY:
            return WORKER_POOL_NO_MEMORY;
        case LOG_TASK_POOL_BUSY:
        case LOG_TASK_POOL_SYNC_ERROR:
        default:
            return WORKER_POOL_RELEASE_ERROR;
    }
}

/*
 * Producer-owned tasks must also be returned, not destroyed, when submission
 * fails. The pool's release API is all-or-nothing; retry a transient
 * synchronization failure and fail fast rather than lose ownership.
 */
static void release_producer_tasks_or_abort(
    log_task_pool_t *task_pool,
    log_task_t *const *tasks,
    size_t task_count
)
{
    for (size_t attempt = 0U; attempt < 2U;
         ++attempt) {
        if (log_task_pool_release_batch(task_pool, tasks, task_count) ==
            LOG_TASK_POOL_OK) {
            return;
        }
    }

    fprintf(
        stderr,
        "LogForge: unable to return producer-owned tasks to the task pool.\n"
    );
    abort();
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
         attempt < 2U;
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
 * Worker callback for raw tasks. Syntax validation is deliberately deferred
 * until the task is exclusively owned by this worker. Invalid records are
 * counted atomically and never reach the application callback or statistics.
 */
static void parse_and_process_raw_task_on_worker(
    log_task_t *task,
    size_t worker_id,
    void *context
)
{
    parallel_processor_context_t *processor_context = context;
    log_task_status_t parse_status = parse_log_task_with_status(task);

    if (parse_status == LOG_TASK_INVALID_RECORD) {
        atomic_fetch_add_explicit(
            &processor_context->invalid_records,
            1U,
            memory_order_relaxed
        );
        return;
    }

    if (parse_status != LOG_TASK_OK) {
        int expected_status = LOG_TASK_OK;
        (void)atomic_compare_exchange_strong_explicit(
            &processor_context->task_parse_status,
            &expected_status,
            (int)parse_status,
            memory_order_relaxed,
            memory_order_relaxed
        );
        return;
    }

    /* Only syntactically valid records count as accepted. */
    atomic_fetch_add_explicit(
        &processor_context->records_accepted,
        1U,
        memory_order_relaxed
    );

    process_task_on_worker(task, worker_id, context);
}

/*
 * Submit every task in a producer-owned batch. A successful partial
 * submission transfers only the accepted prefix; the producer retries the
 * remaining suffix. On failure, every task that was not accepted is
 * destroyed here, so callers can safely reset the batch count.
 */
static log_processor_status_t submit_pending_batch(
    worker_pool_t *pool,
    log_task_t **tasks,
    size_t task_count,
    bool count_accepted_on_submit,
    log_task_pool_t *task_pool,
    log_processor_result_t *result_out
)
{
    size_t offset = 0U;

    while (offset < task_count) {
        size_t submitted_count = 0U;
        worker_pool_status_t pool_status = worker_pool_submit_batch(
            pool,
            &tasks[offset],
            task_count - offset,
            &submitted_count
        );

        if (submitted_count > task_count - offset) {
            submitted_count = 0U;
            pool_status = WORKER_POOL_QUEUE_ERROR;
        }

        for (size_t i = 0U; i < submitted_count; i++) {
            tasks[offset + i] = NULL;
        }

        if (count_accepted_on_submit) {
            result_out->records_accepted += submitted_count;
        }
        offset += submitted_count;

        if (pool_status != WORKER_POOL_OK || submitted_count == 0U) {
            if (task_pool != NULL && offset < task_count) {
                release_producer_tasks_or_abort(
                    task_pool,
                    &tasks[offset],
                    task_count - offset
                );
                for (size_t i = offset; i < task_count; i++) {
                    tasks[i] = NULL;
                }
            } else {
                for (size_t i = offset; i < task_count; i++) {
                    destroy_log_task(tasks[i]);
                    tasks[i] = NULL;
                }
            }

            if (pool_status == WORKER_POOL_OK) {
                pool_status = WORKER_POOL_QUEUE_ERROR;
            }

            return map_worker_pool_status(pool_status);
        }
    }

    return LOG_PROCESSOR_OK;
}

/*
 * Shared implementation for the original single-task and new batch-enabled
 * parallel processor entry points. The legacy mode deliberately retains its
 * original queue calls and producer loop.
 */
static log_processor_status_t log_processor_run_parallel_internal(
    const char *path,
    size_t worker_count,
    size_t queue_capacity,
    size_t batch_size,
    bool batch_enabled,
    bool parse_on_worker,
    bool use_task_pool,
    size_t task_pool_capacity,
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
        process_fn == NULL ||
        (parse_on_worker && !batch_enabled) ||
        (use_task_pool && (!parse_on_worker || !batch_enabled ||
                           task_pool_capacity < batch_size)) ||
        (batch_enabled &&
         (batch_size == 0U || batch_size > queue_capacity))) {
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
        .task_pool = NULL,
        .worker_count = worker_count
    };

    atomic_init(&processor_context.records_processed, 0U);
    atomic_init(&processor_context.records_accepted, 0U);
    atomic_init(&processor_context.invalid_records, 0U);
    atomic_init(&processor_context.task_parse_status, LOG_TASK_OK);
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

    log_task_pool_t *task_pool = NULL;

    if (use_task_pool) {
        log_task_pool_status_t task_pool_status = log_task_pool_create(
            task_pool_capacity,
            &task_pool
        );
        if (task_pool_status != LOG_TASK_POOL_OK) {
            log_reader_close(reader);
            return map_task_pool_status(task_pool_status);
        }
        processor_context.task_pool = task_pool;
    }

    /*
     * Allocate the producer's pointer array only for the batch-enabled path.
     * Keeping this out of the legacy path preserves its allocation sequence
     * and existing fault-injection contracts.
     */
    log_task_t **task_batch = NULL;

    if (batch_enabled) {
        task_batch = calloc(batch_size, sizeof(*task_batch));

        if (task_batch == NULL) {
            log_reader_close(reader);
            if (task_pool != NULL) {
                (void)log_task_pool_destroy(task_pool);
            }
            return LOG_PROCESSOR_NO_MEMORY;
        }
    }

    /*
     * Create the worker pool.
     */
    worker_pool_t *pool = NULL;

    worker_pool_status_t pool_status;

    if (use_task_pool) {
        pool_status = worker_pool_create_with_batch_size_and_release(
            worker_count,
            queue_capacity,
            batch_size,
            parse_and_process_raw_task_on_worker,
            release_task_batch_to_pool,
            &processor_context,
            &pool
        );
    } else if (batch_enabled) {
        pool_status = worker_pool_create_with_batch_size(
            worker_count,
            queue_capacity,
            batch_size,
            parse_on_worker
                ? parse_and_process_raw_task_on_worker
                : process_task_on_worker,
            &processor_context,
            &pool
        );
    } else {
        pool_status = worker_pool_create(
            worker_count,
            queue_capacity,
            process_task_on_worker,
            &processor_context,
            &pool
        );
    }

    if (pool_status != WORKER_POOL_OK) {
        free(task_batch);
        log_reader_close(reader);
        if (task_pool != NULL) {
            (void)log_task_pool_destroy(task_pool);
        }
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
        free(task_batch);
        log_reader_close(reader);

        worker_pool_status_t cleanup_status =
            shutdown_and_destroy_pool(&pool);

        if (task_pool != NULL &&
            log_task_pool_destroy(task_pool) != LOG_TASK_POOL_OK) {
            return LOG_PROCESSOR_WORKER_POOL_ERROR;
        }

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

        free(task_batch);
        log_reader_close(reader);

        worker_pool_status_t cleanup_status =
            shutdown_and_destroy_pool(&pool);

        destroy_worker_service_tables(
            processor_context.worker_stats,
            worker_count
        );
        free(processor_context.worker_stats);
        processor_context.worker_stats = NULL;

        if (task_pool != NULL &&
            log_task_pool_destroy(task_pool) != LOG_TASK_POOL_OK) {
            return LOG_PROCESSOR_WORKER_POOL_ERROR;
        }

        if (cleanup_status != WORKER_POOL_OK) {
            return LOG_PROCESSOR_WORKER_POOL_ERROR;
        }

        return map_worker_pool_status(pool_status);
    }

    log_processor_status_t processing_status = LOG_PROCESSOR_OK;

    /*
     * Producer loop.
     *
     * The legacy path submits one task immediately. The batch path fills a
     * producer-owned array and submits it when full or at end-of-input.
     */
    if (!batch_enabled) {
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

                    /* Attempt to transfer task ownership to the pool. */
                    pool_status = worker_pool_submit(pool, task);

                    if (pool_status != WORKER_POOL_OK) {
                        /* Ownership remains with the producer on failure. */
                        destroy_log_task(task);
                        processing_status =
                            map_worker_pool_status(pool_status);
                        goto processing_finished;
                    }

                    /* Ownership has transferred to the worker pool. */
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
    } else if (use_task_pool) {
        size_t pending_count = 0U;

        for (;;) {
            const char *line = NULL;
            reader_status = log_reader_next_line(reader, &line);
            result_out->lines_read = log_reader_line_number(reader);

            switch (reader_status) {
                case LOG_READER_OK: {
                    if (line == NULL) {
                        if (pending_count > 0U) {
                            (void)submit_pending_batch(
                                pool, task_batch, pending_count, false,
                                task_pool, result_out
                            );
                            pending_count = 0U;
                        }
                        processing_status = LOG_PROCESSOR_READER_ERROR;
                        goto processing_finished;
                    }

                    log_task_t *acquired_tasks[1] = {NULL};
                    size_t acquired_count = 0U;
                    log_task_pool_status_t task_pool_status =
                        log_task_pool_acquire_batch(
                            task_pool,
                            1U,
                            acquired_tasks,
                            &acquired_count
                        );

                    if (task_pool_status != LOG_TASK_POOL_OK ||
                        acquired_count != 1U || acquired_tasks[0] == NULL) {
                        if (pending_count > 0U) {
                            (void)submit_pending_batch(
                                pool, task_batch, pending_count, false,
                                task_pool, result_out
                            );
                            pending_count = 0U;
                        }
                        processing_status = task_pool_status == LOG_TASK_POOL_OK
                            ? LOG_PROCESSOR_WORKER_POOL_ERROR
                            : map_task_pool_status(task_pool_status);
                        goto processing_finished;
                    }

                    log_task_t *task = acquired_tasks[0];
                    task_pool_status = log_task_pool_set_input(
                        task_pool,
                        task,
                        line
                    );

                    if (task_pool_status != LOG_TASK_POOL_OK) {
                        release_producer_tasks_or_abort(
                            task_pool,
                            acquired_tasks,
                            1U
                        );
                        if (pending_count > 0U) {
                            (void)submit_pending_batch(
                                pool, task_batch, pending_count, false,
                                task_pool, result_out
                            );
                            pending_count = 0U;
                        }
                        processing_status = map_task_pool_status(task_pool_status);
                        goto processing_finished;
                    }

                    task_batch[pending_count++] = task;

                    if (pending_count == batch_size) {
                        processing_status = submit_pending_batch(
                            pool,
                            task_batch,
                            pending_count,
                            false,
                            task_pool,
                            result_out
                        );
                        pending_count = 0U;
                        if (processing_status != LOG_PROCESSOR_OK) {
                            goto processing_finished;
                        }
                    }
                    break;
                }

                case LOG_READER_INVALID_RECORD:
                    atomic_fetch_add_explicit(
                        &processor_context.invalid_records,
                        1U,
                        memory_order_relaxed
                    );
                    break;

                case LOG_READER_EOF:
                    if (pending_count > 0U) {
                        processing_status = submit_pending_batch(
                            pool,
                            task_batch,
                            pending_count,
                            false,
                            task_pool,
                            result_out
                        );
                        pending_count = 0U;
                    }
                    goto processing_finished;

                case LOG_READER_NO_MEMORY:
                    if (pending_count > 0U) {
                        (void)submit_pending_batch(
                            pool,
                            task_batch,
                            pending_count,
                            false,
                            task_pool,
                            result_out
                        );
                        pending_count = 0U;
                    }
                    processing_status = LOG_PROCESSOR_NO_MEMORY;
                    goto processing_finished;

                case LOG_READER_IO_ERROR:
                    if (pending_count > 0U) {
                        (void)submit_pending_batch(
                            pool,
                            task_batch,
                            pending_count,
                            false,
                            task_pool,
                            result_out
                        );
                        pending_count = 0U;
                    }
                    processing_status = LOG_PROCESSOR_IO_ERROR;
                    goto processing_finished;

                default:
                    if (pending_count > 0U) {
                        (void)submit_pending_batch(
                            pool,
                            task_batch,
                            pending_count,
                            false,
                            task_pool,
                            result_out
                        );
                        pending_count = 0U;
                    }
                    processing_status = LOG_PROCESSOR_READER_ERROR;
                    goto processing_finished;
            }
        }
    } else {
        size_t pending_count = 0U;

        for (;;) {
            log_task_t *task = NULL;

            reader_status = parse_on_worker
                ? log_reader_next_raw(reader, &task)
                : log_reader_next(reader, &task);
            result_out->lines_read = log_reader_line_number(reader);

            switch (reader_status) {
                case LOG_READER_OK:
                    if (task == NULL) {
                        /* Preserve already-read work before stopping. */
                        if (pending_count > 0U) {
                            (void)submit_pending_batch(
                                pool, task_batch, pending_count, !parse_on_worker,
                                use_task_pool ? task_pool : NULL, result_out
                            );
                            pending_count = 0U;
                        }

                        processing_status = LOG_PROCESSOR_READER_ERROR;
                        goto processing_finished;
                    }

                    task_batch[pending_count++] = task;

                    if (pending_count == batch_size) {
                        processing_status = submit_pending_batch(
                            pool, task_batch, pending_count, !parse_on_worker,
                                use_task_pool ? task_pool : NULL, result_out
                        );
                        pending_count = 0U;

                        if (processing_status != LOG_PROCESSOR_OK) {
                            goto processing_finished;
                        }
                    }
                    break;

                case LOG_READER_INVALID_RECORD:
                    if (parse_on_worker) {
                        atomic_fetch_add_explicit(
                            &processor_context.invalid_records,
                            1U,
                            memory_order_relaxed
                        );
                    } else {
                        result_out->invalid_records++;
                    }
                    break;

                case LOG_READER_EOF:
                    if (pending_count > 0U) {
                        processing_status = submit_pending_batch(
                            pool, task_batch, pending_count, !parse_on_worker,
                                use_task_pool ? task_pool : NULL, result_out
                        );
                        pending_count = 0U;
                    }
                    goto processing_finished;

                case LOG_READER_NO_MEMORY:
                    /* Submit earlier valid records, but preserve reader error. */
                    if (pending_count > 0U) {
                        (void)submit_pending_batch(
                            pool, task_batch, pending_count, !parse_on_worker,
                                use_task_pool ? task_pool : NULL, result_out
                        );
                        pending_count = 0U;
                    }
                    processing_status = LOG_PROCESSOR_NO_MEMORY;
                    goto processing_finished;

                case LOG_READER_IO_ERROR:
                    if (pending_count > 0U) {
                        (void)submit_pending_batch(
                            pool, task_batch, pending_count, !parse_on_worker,
                                use_task_pool ? task_pool : NULL, result_out
                        );
                        pending_count = 0U;
                    }
                    processing_status = LOG_PROCESSOR_IO_ERROR;
                    goto processing_finished;

                default:
                    destroy_log_task(task);
                    if (pending_count > 0U) {
                        (void)submit_pending_batch(
                            pool, task_batch, pending_count, !parse_on_worker,
                                use_task_pool ? task_pool : NULL, result_out
                        );
                        pending_count = 0U;
                    }
                    processing_status = LOG_PROCESSOR_READER_ERROR;
                    goto processing_finished;
            }
        }
    }


processing_finished:

    /*
     * Stop the producer first. All submit calls have returned, so the
     * producer's pointer array is no longer needed by the pool.
     */
    log_reader_close(reader);
    free(task_batch);
    task_batch = NULL;

    /*
     * Close the queue and wait for all accepted tasks to finish.
     *
     * This is essential: processor_context and the caller's context
     * must remain valid until every worker has terminated.
     */
    worker_pool_status_t shutdown_status =
        shutdown_and_destroy_pool(&pool);

    if (task_pool != NULL) {
        log_task_pool_status_t destroy_status =
            log_task_pool_destroy(task_pool);
        processor_context.task_pool = NULL;
        task_pool = NULL;
        if (destroy_status != LOG_TASK_POOL_OK &&
            processing_status == LOG_PROCESSOR_OK) {
            processing_status = map_task_pool_status(destroy_status);
        }
    }

    /*
     * Successful pool destruction proves that all created workers have
     * terminated. It is now safe to read the final completion counter.
     */
    result_out->records_processed =
        atomic_load_explicit(
            &processor_context.records_processed,
            memory_order_relaxed
        );

    int worker_task_parse_status = atomic_load_explicit(
        &processor_context.task_parse_status,
        memory_order_relaxed
    );

    if (parse_on_worker) {
        result_out->records_accepted = atomic_load_explicit(
            &processor_context.records_accepted,
            memory_order_relaxed
        );
        result_out->invalid_records = atomic_load_explicit(
            &processor_context.invalid_records,
            memory_order_relaxed
        );
    }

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

    if (worker_task_parse_status == LOG_TASK_NO_MEMORY) {
        return LOG_PROCESSOR_NO_MEMORY;
    }
    if (worker_task_parse_status != LOG_TASK_OK) {
        return LOG_PROCESSOR_READER_ERROR;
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

log_processor_status_t log_processor_run_parallel(
    const char *path,
    size_t worker_count,
    size_t queue_capacity,
    log_processor_callback_fn process_fn,
    void *context,
    log_processor_result_t *result_out
)
{
    return log_processor_run_parallel_internal(
        path,
        worker_count,
        queue_capacity,
        0U,
        false,
        false,
        false,
        0U,
        process_fn,
        context,
        result_out
    );
}

log_processor_status_t log_processor_run_parallel_batched(
    const char *path,
    size_t worker_count,
    size_t queue_capacity,
    size_t batch_size,
    log_processor_callback_fn process_fn,
    void *context,
    log_processor_result_t *result_out
)
{
    return log_processor_run_parallel_internal(
        path,
        worker_count,
        queue_capacity,
        batch_size,
        true,
        false,
        false,
        0U,
        process_fn,
        context,
        result_out
    );
}

log_processor_status_t log_processor_run_parallel_batched_parsing(
    const char *path,
    size_t worker_count,
    size_t queue_capacity,
    size_t batch_size,
    log_processor_callback_fn process_fn,
    void *context,
    log_processor_result_t *result_out
)
{
    return log_processor_run_parallel_internal(
        path,
        worker_count,
        queue_capacity,
        batch_size,
        true,
        true,
        false,
        0U,
        process_fn,
        context,
        result_out
    );
}

log_processor_status_t log_processor_run_parallel_batched_parsing_with_task_pool(
    const char *path,
    size_t worker_count,
    size_t queue_capacity,
    size_t batch_size,
    size_t task_pool_capacity,
    log_processor_callback_fn process_fn,
    void *context,
    log_processor_result_t *result_out
)
{
    return log_processor_run_parallel_internal(
        path,
        worker_count,
        queue_capacity,
        batch_size,
        true,
        true,
        true,
        task_pool_capacity,
        process_fn,
        context,
        result_out
    );
}

