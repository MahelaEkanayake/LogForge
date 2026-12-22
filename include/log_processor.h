#ifndef LOGFORGE_LOG_PROCESSOR_H
#define LOGFORGE_LOG_PROCESSOR_H

#include <stddef.h>

#include "log_record.h"
#include "log_stats.h"


/* Results returned by log-processing operations. */
typedef enum {
    LOG_PROCESSOR_OK = 0,
    LOG_PROCESSOR_INVALID_ARGUMENT,
    LOG_PROCESSOR_OPEN_FAILED,
    LOG_PROCESSOR_NO_MEMORY,
    LOG_PROCESSOR_IO_ERROR,
    LOG_PROCESSOR_READER_ERROR,
    LOG_PROCESSOR_WORKER_POOL_ERROR,
    LOG_PROCESSOR_STATS_ERROR
} log_processor_status_t;


/*
 * Log-processing callback.
 *
 * record:
 *   Borrowed, read-only pointer to the parsed record.
 *   Valid only during callback execution.
 *
 * worker_id:
 *   Sequential mode: always zero.
 *   Parallel mode: unique worker identifier within the pool.
 *
 * context:
 *   Caller-provided context pointer.
 *
 * In parallel mode, multiple workers may invoke this callback
 * concurrently. The caller must synchronize shared context data.
 *
 * The callback must not retain the record pointer after returning.
 */
typedef void (*log_processor_callback_fn)(
    const log_record_t *record,
    size_t worker_id,
    void *context
);


/* Processing statistics for a single execution. */
typedef struct {
    size_t lines_read;
    size_t records_accepted;
    size_t records_processed;
    size_t invalid_records;
    log_aggregate_stats_t aggregate_stats;
    log_service_table_t service_stats;
} log_processor_result_t;

/*
 * Release service-statistics memory owned by a processing result and reset
 * the complete result to zero. Safe for NULL and zero-initialized results.
 *
 * A result must be destroyed before it is reused or allowed to leave scope.
 */
void log_processor_result_destroy(log_processor_result_t *result);


/*
 * Processes a log file sequentially.
 *
 * Valid records are processed one at a time.
 * Sequential processing always uses worker_id zero.
 *
 * Malformed records are skipped.
 * Fatal reader and allocation errors stop processing.
 *
 * result_out must be zero-initialized and must not own a previous live result.
 * Destroy a previous result with log_processor_result_destroy() before reuse.
 * The processor initializes result_out before processing. Partial results,
 * including severity and service statistics, remain available after failure.
 */
log_processor_status_t log_processor_run_sequential(
    const char *path,
    log_processor_callback_fn process_fn,
    void *context,
    log_processor_result_t *result_out
);


/*
 * Processes a log file using a worker thread pool.
 *
 * worker_count:
 *   Number of worker threads. Must be greater than zero.
 *
 * queue_capacity:
 *   Maximum number of pending tasks. Must be greater than zero.
 *
 * process_fn:
 *   Callback invoked concurrently by the worker threads.
 *
 * context:
 *   Shared callback context. May be NULL.
 *
 * result_out:
 *   Receives processing statistics. Must not be NULL.
 *
 * Behaviour:
 *   - The calling thread reads the input file.
 *   - Valid tasks are submitted to the bounded worker queue.
 *   - Submission blocks when the queue is full.
 *   - Workers process accepted tasks concurrently.
 *   - Workers destroy tasks after callbacks return.
 *   - Malformed records are skipped.
 *   - Fatal errors stop new submissions.
 *   - Accepted tasks are drained during graceful shutdown.
 *
 * The caller must keep context alive until this function returns.
 * Shared context access must be synchronized by the caller.
 * If the worker pool cannot be safely stopped after bounded cleanup retries,
 * the implementation terminates the process rather than return while a worker
 * might still reference the callback context.
 *
 * result_out must be zero-initialized and must not own a previous live result.
 * Destroy a previous result with log_processor_result_destroy() before reuse.
 * The result structure is initialized before processing. Partial results,
 * including severity and service statistics, remain available on failure.
 *
 * records_accepted counts individual tasks successfully transferred to the
 * worker pool (including tasks transferred as part of a batch).
 * records_processed counts completed callbacks. aggregate_stats contains
 * per-severity totals for callbacks that were successfully recorded.
 * service_stats owns the merged per-service statistics and must be destroyed
 * by the caller with log_processor_result_destroy().
 */
log_processor_status_t log_processor_run_parallel(
    const char *path,
    size_t worker_count,
    size_t queue_capacity,
    log_processor_callback_fn process_fn,
    void *context,
    log_processor_result_t *result_out
);

/*
 * Processes a log file using a batch-enabled worker pool.
 *
 * batch_size is the maximum number of tasks collected by the producer before
 * submission and the maximum number of tasks retrieved by each worker in one
 * queue operation. It must be greater than zero and no larger than
 * queue_capacity. The producer submits a final partial batch at EOF and also
 * attempts to submit already-read tasks before reporting a fatal reader error.
 *
 * All callback, result ownership, error-priority, and graceful-shutdown rules
 * are the same as log_processor_run_parallel(). The original parallel API
 * remains a single-task submission path.
 */
log_processor_status_t log_processor_run_parallel_batched(
    const char *path,
    size_t worker_count,
    size_t queue_capacity,
    size_t batch_size,
    log_processor_callback_fn process_fn,
    void *context,
    log_processor_result_t *result_out
);

/*
 * Processes raw log lines using a batch-enabled worker pool that parses each
 * task on the worker that owns it.
 *
 * The producer reads and copies raw lines into independently owned tasks.
 * Workers parse those tasks before invoking process_fn. Syntactically invalid
 * records are skipped and counted; they do not invoke the callback or update
 * statistics. Embedded NUL bytes are rejected by the reader and counted as
 * invalid records.
 *
 * batch_size must be greater than zero and no larger than queue_capacity.
 * All callback, result ownership, fatal reader error, and graceful shutdown
 * rules otherwise match log_processor_run_parallel_batched().
 *
 * Counter semantics for this API:
 *   lines_read: every consumed input line, including malformed lines.
 *   records_accepted: raw tasks successfully parsed and eligible for callback.
 *   records_processed: callbacks that completed.
 *   invalid_records: malformed syntax plus lines containing embedded NUL.
 *
 * result_out must be zero-initialized and destroyed before reuse.
 */
log_processor_status_t log_processor_run_parallel_batched_parsing(
    const char *path,
    size_t worker_count,
    size_t queue_capacity,
    size_t batch_size,
    log_processor_callback_fn process_fn,
    void *context,
    log_processor_result_t *result_out
);

/*
 * Processes raw log lines using worker-side parsing and a bounded reusable
 * task pool. The producer borrows each line from the reader, copies it into
 * an acquired pool slot, and submits task batches. Workers parse and process
 * tasks, then return completed batches to the pool through the worker-pool
 * release callback.
 *
 * task_pool_capacity is the number of reusable task slots and must be at
 * least batch_size. A capacity equal to batch_size is valid but may reduce
 * overlap between producer and workers; larger capacities allow more
 * in-flight work. queue_capacity and batch_size retain the constraints of
 * log_processor_run_parallel_batched_parsing().
 *
 * Counter semantics, callback lifetime, partial-result behaviour and
 * statistics ownership match log_processor_run_parallel_batched_parsing().
 */
log_processor_status_t log_processor_run_parallel_batched_parsing_with_task_pool(
    const char *path,
    size_t worker_count,
    size_t queue_capacity,
    size_t batch_size,
    size_t task_pool_capacity,
    log_processor_callback_fn process_fn,
    void *context,
    log_processor_result_t *result_out
);

#endif /* LOGFORGE_LOG_PROCESSOR_H */
