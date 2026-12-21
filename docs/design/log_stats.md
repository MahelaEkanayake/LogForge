# Per-worker Statistics Design

## 1. Purpose

The statistics module counts successfully processed records by severity and
combines worker-local results into one aggregate. It is integrated into the
M6.2 processing engine without adding a shared mutex to the record-processing
path.

## 2. Data model

`log_worker_stats_t` contains a completed-record count and one counter for each
valid `log_level_t` value. `LOG_LEVEL_COUNT` is the number of valid severity
slots and is not itself a severity. `log_aggregate_stats_t` has the same count
shape and represents the merged result.

`log_stats_record()` validates its pointers and severity, checks both counters
for `SIZE_MAX` overflow before changing either, and increments the record and
severity totals together. Failure leaves the worker statistics unchanged.

`log_stats_aggregate()` accumulates every worker slot into a temporary
aggregate. It checks each addition for overflow and writes `aggregate_out`
only after the full merge succeeds. A zero-worker merge is valid and produces
zero totals.

## 3. Ownership and concurrency

Sequential processing owns one zero-initialized `log_worker_stats_t` on its
stack. It records each record after the application callback returns.

Parallel processing allocates a zero-initialized array with one slot per worker
before starting the worker pool. The worker pool assigns each worker a stable
ID in `[0, worker_count)`. Worker `i` is the only thread that writes
`worker_stats[i]`; all other workers write different elements. The processor
checks the worker ID before indexing the array.

No statistics lock is acquired for normal counter updates. The array is not
read by the aggregator until the pool has shut down and all worker threads
have been joined. Thread termination therefore establishes the required
completion boundary before aggregation.

The parallel processor separately maintains an atomic completed-callback
count, because that count reflects callback completion even if a subsequent
statistics update reports an internal error. An atomic statistics status
communicates such an error from workers to the processor after joining.

## 4. Result and error semantics

`log_processor_result_t.aggregate_stats` contains the statistics accumulated
for callbacks successfully recorded by the statistics module. On a successful
processing run, `aggregate_stats.records_processed` equals the processor's
`records_processed`. On an exceptional statistics-update failure, the processor
returns `LOG_PROCESSOR_STATS_ERROR`; the processor completion count still
reflects callbacks that returned, while aggregate statistics may be partial.

If a reader or producer-side processing error already occurred, that original
error takes precedence over a later statistics or worker-shutdown error.
Partial aggregate statistics remain available after such failures.

The per-worker array is released only after worker shutdown and aggregation.
If the pool cannot be safely shut down and destroyed under the processor's
bounded cleanup policy, the processor fails fast rather than freeing state
that a worker might still access.

## 5. Scope

M6.2 implements severity counters only. Per-service statistics, error-prone
service ranking, and CLI severity-summary presentation are separate later M6
stages.
