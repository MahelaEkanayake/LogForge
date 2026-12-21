# Per-worker Statistics Design

## 1. Purpose

The statistics module counts successfully processed records by severity and
service, and combines worker-local results after processing. M6.2 introduced
severity aggregation; M6.3 adds worker-owned service tables and service-table
aggregation without adding a shared mutex to the record-processing path.

## 2. Data model

`log_worker_stats_t` contains a completed-record count, one counter for each
valid `log_level_t` value, and a worker-owned `log_service_table_t`.
`LOG_LEVEL_COUNT` is the number of valid severity slots and is not itself a
severity. `log_aggregate_stats_t` has the severity count shape and represents
the merged severity result.

`log_stats_record()` remains the severity-only primitive. Processor paths use
`log_worker_stats_record()`: it validates severity and worker counters first,
records the service through the failure-atomic service-table API, then commits
the worker severity counters. Thus a failed service allocation does not leave
severity counters incremented for that record.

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
`worker_stats[i]`, including its embedded service table; all other workers
write different elements. The processor checks the worker ID before indexing
the array.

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
`records_processed`. On a statistics-update failure, the processor completion count still
reflects callbacks that returned, while aggregate statistics may be partial.
A service allocation failure maps to `LOG_PROCESSOR_NO_MEMORY`; other
statistics validation or overflow failures map to `LOG_PROCESSOR_STATS_ERROR`.

If a reader or producer-side processing error already occurred, that original
error takes precedence over a later statistics or worker-shutdown error.
Partial aggregate statistics remain available after such failures.

After worker shutdown, `log_stats_aggregate()` combines severity counters and
`log_service_table_aggregate()` merges service entries by exact, case-sensitive
name. The worker-local tables are destroyed only after the result-owned service
table has been constructed. If service aggregation fails, the result retains
a valid partial table that the caller must still destroy.

`log_processor_result_t` owns its `service_stats` table. Callers must
zero-initialize a result before first use and call
`log_processor_result_destroy()` after inspecting it, including when processing
returns an error with partial results. Destroy the result before reusing it.

The per-worker array is released only after worker shutdown and aggregation.
If the pool cannot be safely shut down and destroyed under the processor's
bounded cleanup policy, the processor fails fast rather than freeing state
that a worker might still access.

## 5. Service error ranking — M6.4

`log_service_table_rank_errors()` creates a separate ranking of services by
`severity_counts[LOG_ERROR]`. It excludes services with zero ERROR records and
orders eligible entries by descending error count. Equal counts are ordered by
ascending `strcmp()` comparison of service names, making the result
deterministic for a fixed set of service names and counts.

The function validates the table representation and verifies that the observed
number of occupied slots equals `table->count`. It counts eligible services,
allocates one result array, fills it with borrowed pointers to service entries
and snapshots of their error counts, then sorts the array with `qsort()`. The
hash table itself is not modified. A zero limit or no eligible services is a
successful empty result (`NULL` array and zero result count).

The caller owns and must `free()` the returned ranking array. The service
pointers inside it are borrowed from the source table; the source table must
remain alive and unchanged while those pointers are used. The API does not add
synchronization, so callers must not rank concurrently with table mutation.
Allocation failure and size-multiplication overflow are reported without
modifying the caller's output parameters.

For `C` table slots and `E` services with at least one ERROR record, the current
implementation takes O(C + E log E) time and O(E) additional memory. It sorts
all eligible services before applying the requested result limit. Ranking is
performed after processing and does not add work to the record-processing hot
path.

## 6. Scope

M6.2 implements severity counters; M6.3 adds per-worker service tables and
merges them into result-owned service statistics. M6.3.6 adds a high-cardinality
correctness/stress regression covering 4,096 distinct service names in
sequential and parallel processing. M6.4 adds the service error-ranking API and
CLI top-five presentation. JSON output remains future work; systematic
benchmarking is tracked separately under M8.
