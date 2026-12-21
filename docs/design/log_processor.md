# Log Processor Design

## 1. Purpose

The log processor connects the M2 file reader to either a sequential callback
path or the M4 worker pool. It owns the reader and coordinates task ownership,
processing results, worker-pool shutdown, and per-worker severity and service
statistics. The result owns an aggregated per-service table and the caller
releases it with `log_processor_result_destroy()`.

## 2. Processing architecture

```text
                         Input log file
                               |
                               v
                          log_reader_t
                               |
                     parsed log_task_t
                               |
                 +-------------+-------------+
                 |                           |
                 v                           v
          Sequential mode              Parallel mode
                 |                     bounded worker queue
                 v                           |
       application callback          +-------+-------+
                 |                    |       |       |
                 v                    v       v       v
             stats[0]              worker0 worker1 workerN
                                      |       |       |
                                  callback callback callback
                                  adapter  adapter  adapter
                                      |       |       |
                                   stats[0] stats[1] stats[N]
                                      |       |       |
                                      +-------+-------+
                                              |
                                   pool shutdown and joining
                                              |
                                      statistics merge
                                      /               \
                              severity totals    service tables
                                      \               /
                                       result-owned summary
```

The calling thread reads the file in both modes. Sequential mode invokes the
application callback directly. Parallel mode submits each valid task to the
bounded worker pool; workers invoke the callback concurrently.

## 3. Public interface

The public interface is declared in `include/log_processor.h`.

- `log_processor_run_sequential()` reads and processes one task at a time. Its
  callback receives worker ID zero.
- `log_processor_run_parallel()` reads on the caller thread and submits tasks
  to a worker pool configured by `worker_count` and `queue_capacity`.
- `log_processor_result_t` reports lines read, records accepted, records
  processed, invalid records, `aggregate_stats` (total and per-severity
  counters), and `service_stats` (the merged per-service table).
- `log_processor_result_destroy()` releases the result-owned service table and
  resets the result. A result must be zero-initialized before first use and
  destroyed before reuse or leaving scope.

The callback receives a borrowed, read-only `log_record_t` pointer. It is valid
only for the duration of the callback. A callback must not retain that pointer.
In parallel mode, multiple callbacks may execute concurrently; the caller must
synchronize mutable data in the shared context. The caller must keep that
context alive until the processing function returns.

## 4. Task ownership

### 4.1 Sequential mode

The reader creates an owned task for each valid record. The processor owns the
task, invokes the callback with `&task->record`, increments the completed
count after the callback returns, and destroys the task.

### 4.2 Parallel mode

The producer owns a task until `worker_pool_submit()` succeeds. A successful
submission transfers ownership to the pool. If submission fails, the producer
destroys the task because ownership was not transferred. A worker owns a task
after popping it from the queue, borrows it during the callback, and destroys
it after the callback returns.

Malformed records are counted and skipped. Fatal reader or submission errors
stop further submissions. Tasks already accepted by the pool are drained by
graceful shutdown when possible.

## 5. Result semantics

| Field | Meaning |
|---|---|
| `lines_read` | Number of input lines consumed by the reader, including malformed lines. |
| `records_accepted` | Sequential mode: valid tasks accepted for callback processing. Parallel mode: successful worker-pool submissions. |
| `records_processed` | Number of callbacks that returned normally. |
| `invalid_records` | Number of malformed records skipped by the reader. |
| `aggregate_stats.records_processed` | Number of callbacks successfully recorded by the statistics module. On a successful run, this equals `records_processed`. |
| `aggregate_stats.severity_counts[level]` | Number of processed records at each valid severity. Malformed records are excluded. |
| `service_stats.count` | Number of distinct service names represented in the result. |
| `service_stats.entries[slot]` | Per-service record total and severity distribution. Empty slots have a NULL service name. |

The result structure is zero-initialized before processing. On fatal errors,
partial severity and service results remain available. The caller must destroy
the result with `log_processor_result_destroy()` even when processing returns an
error, because partial service statistics may own allocations. In parallel
mode, the completion counter is atomic because callbacks run on multiple
workers. It is read after pool shutdown and destruction have established that
all workers have terminated. Worker `i` updates only `worker_stats[i]`,
including its own service table. After joining, the processor merges severity
counters and merges service entries into the result-owned table, then destroys
every worker-local table.

## 6. Error handling and shutdown

The processor maps reader and worker-pool statuses into
`log_processor_status_t`. Reader allocation and I/O failures stop the producer;
accepted work is still passed through the pool's graceful shutdown path. An
original processing error takes precedence over a later cleanup status.

The parallel callback context is allocated on the processor function's stack
and borrowed by every worker. The per-worker statistics array is heap-allocated
before the pool starts and remains alive until every worker has terminated and
aggregation has completed. Therefore, the function must not return or free
these objects while a worker could still reference them. `shutdown_and_destroy_pool()`
performs a bounded cleanup retry using the worker pool's retryable shutdown
contract. A successful pool destruction is required before the processor
reads the final completion count or returns. If the pool cannot be safely
shut down and destroyed after the bounded attempts, the processor fails fast
with `abort()` rather than risk returning while a worker may still be active.

Lifecycle calls (`start`, `shutdown`, and `destroy`) remain externally
serialized as required by the worker-pool API. The processor itself is the
sole lifecycle caller for its internally created pool.

## 7. Statistics collection and error handling

Sequential mode owns one zero-initialized `log_worker_stats_t` on its stack and
records severity and service totals after its application callback returns.
Parallel mode allocates one statistics slot per worker with `calloc()`. The
worker callback updates only the slot indexed by its stable worker ID; no
shared statistics mutex is used on the record-processing path. A defensive
worker-ID check prevents an out-of-range write. `log_worker_stats_record()`
checks severity-counter overflow before attempting the failure-atomic service
table update, then commits severity counters only after service recording
succeeds. Statistics update failures are captured in an atomic status field.
`LOG_STATS_NO_MEMORY` maps to `LOG_PROCESSOR_NO_MEMORY`; other statistics
invariant or overflow errors map to `LOG_PROCESSOR_STATS_ERROR`.

The processor aggregates partial statistics after shutdown even when the
producer encounters an input, allocation, or submission error. Service-table
aggregation merges equal service names across workers and retains a valid
partial result if an allocation or overflow error interrupts the merge. The
original producer-side processing error retains precedence over later
statistics or worker-shutdown errors.

## 8. Scope boundaries

M6.2 implements per-worker severity counting and aggregation. M6.3 adds
per-worker service tables, post-shutdown service aggregation, result ownership,
and CLI presentation of distinct services and service-level severity totals.
M6.3.6 validates the sequential and parallel processor paths with a generated
input containing 4,096 distinct service names. M6.4 adds service error ranking
as a post-processing operation over the result-owned service table; the ranking
is performed by the statistics module after the processor has completed and is
not part of the record-processing hot path. JSON output remains future work;
systematic benchmarking is tracked under M8.
