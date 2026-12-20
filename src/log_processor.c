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
    atomic_size_t records_processed;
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

    log_reader_t *reader = NULL;

    log_reader_status_t reader_status =
        log_reader_open(path, &reader);

    if (reader_status != LOG_READER_OK) {
        return map_reader_open_status(reader_status);
    }

    for (;;) {
        log_task_t *task = NULL;

        reader_status = log_reader_next(reader, &task);

        result_out->lines_read =
            log_reader_line_number(reader);

        switch (reader_status) {

            case LOG_READER_OK:

                if (task == NULL) {
                    log_reader_close(reader);
                    return LOG_PROCESSOR_READER_ERROR;
                }

                result_out->records_accepted++;

                process_fn(
                    &task->record,
                    0,
                    context
                );

                result_out->records_processed++;

                destroy_log_task(task);

                break;

            case LOG_READER_INVALID_RECORD:

                result_out->invalid_records++;

                break;

            case LOG_READER_EOF:

                log_reader_close(reader);

                return LOG_PROCESSOR_OK;

            case LOG_READER_NO_MEMORY:

                log_reader_close(reader);

                return LOG_PROCESSOR_NO_MEMORY;

            case LOG_READER_IO_ERROR:

                log_reader_close(reader);

                return LOG_PROCESSOR_IO_ERROR;

            default:

                destroy_log_task(task);
                log_reader_close(reader);

                return LOG_PROCESSOR_READER_ERROR;
        }
    }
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

    /*
     * Count completion only after the application callback returns.
     * Multiple workers can update this counter concurrently.
     */
    atomic_fetch_add_explicit(
        &processor_context->records_processed,
        1,
        memory_order_relaxed
    );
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
        .user_context = context
    };

    atomic_init(
        &processor_context.records_processed,
        0
    );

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
     * Start the worker threads.
     */
    pool_status = worker_pool_start(pool);

    if (pool_status != WORKER_POOL_OK) {

        log_reader_close(reader);

        worker_pool_status_t cleanup_status =
            shutdown_and_destroy_pool(&pool);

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

    /*
     * Preserve the original processing error if one occurred.
     */
    if (processing_status != LOG_PROCESSOR_OK) {
        return processing_status;
    }

    if (shutdown_status != WORKER_POOL_OK) {
        return LOG_PROCESSOR_WORKER_POOL_ERROR;
    }

    return LOG_PROCESSOR_OK;
}
