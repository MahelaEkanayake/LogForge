# Reusable Task-Pool Processor Integration

## Purpose

The task-pool processor connects the standalone reusable task pool to the
worker-parsed processing pipeline. It retains the existing sequential,
parallel, batched, and worker-parsed processor APIs; the pooled mode is an
additional entry point.

Public entry point:

```c
log_processor_run_parallel_batched_parsing_with_task_pool(
    path,
    worker_count,
    queue_capacity,
    batch_size,
    task_pool_capacity,
    process_fn,
    context,
    result_out
);
```

`task_pool_capacity` is the number of reusable task slots and must be at least
`batch_size`. `batch_size` must be positive and no greater than
`queue_capacity`.

## Data flow

```text
                         FILE
                          |
                          v
                   log_reader_next_line
                  (borrowed getline buffer)
                          |
                          v
                  log_task_pool_acquire
                          |
                          v
                  log_task_pool_set_input
                   (copies the line)
                          |
                          v
                    Producer batch
                          |
                          v
                    Worker queue
                          |
                +---------+---------+
                |         |         |
                v         v         v
              Worker 0  Worker 1  Worker N
                |         |         |
                v         v         v
              Parse     Parse     Parse
                |         |         |
                v         v         v
             Callback  Callback  Callback
                |         |         |
                +---------+---------+
                          |
                          v
               custom batch release callback
                          |
                          v
                      Task pool
```

The reader exposes a borrowed line pointer that remains valid only until the
next reader call. The producer therefore copies each valid line into an
acquired task slot before reading another line. The task pool retains each
slot's input buffer; `realloc()` is needed only when a later record exceeds its
current capacity.

## Ownership lifecycle

Each task has exactly one owner at a time:

```text
FREE
  -> PRODUCER_OWNED
  -> QUEUE_OWNED
  -> WORKER_OWNED
  -> FREE
```

The producer obtains slots from `log_task_pool_acquire_batch()` and prepares
them with `log_task_pool_set_input()`. Successful queue submission transfers
the accepted prefix to the worker pool. Workers parse and process the task,
then the worker pool calls the custom batch-release adapter. The adapter
returns the complete batch to `log_task_pool_release_batch()`.

If queue submission fails, tasks in the unaccepted suffix remain producer-
owned and are returned directly to the task pool. If a worker's custom release
callback fails, the worker pool retains the pointers and retries release
while shutting down. The task pool is destroyed only after the worker pool
has been shut down and all task slots have returned.

## Backpressure and capacity

Task-pool capacity is bounded. If no free slot is available, the producer
blocks in `log_task_pool_acquire_batch()` until a worker returns completed
tasks. A capacity equal to `batch_size` is valid: the producer fills one batch
and submits it before acquiring more slots. A larger capacity permits more
producer/queue/worker overlap, at the cost of more task structures and
potentially more retained input-buffer memory.

The API deliberately requires `task_pool_capacity >= batch_size` so the
producer can always complete a batch before waiting for slots that are held
by its own unfinished batch.

## Statistics and error semantics

Parsing remains worker-side. Syntactically invalid records are counted by the
workers; embedded-NUL lines are rejected by the reader and counted by the
producer. Both contribute to `invalid_records`. Only successfully parsed
records contribute to `records_accepted`; only callbacks that return
contribute to `records_processed`.

Severity and per-service statistics continue to use worker-local statistics
and are aggregated after all workers have terminated. The result ownership
contract is unchanged: callers must release service-statistics memory with
`log_processor_result_destroy()`.

Reader I/O errors preserve already-read tasks by submitting the producer's
partial batch before shutdown. Accepted tasks are drained before the task pool
is destroyed. The existing processor entry points retain their original
allocation and ownership paths.

## Non-goals

This integration does not introduce lock-free queues, multiple file-reader
threads, direct I/O, `mmap()`, or a claim of improved throughput. Those require
separate experiments. The effect of task reuse must be measured against the
existing worker-parsed implementation using the same dataset and benchmark
settings.
