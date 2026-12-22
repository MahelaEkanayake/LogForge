# Log Task and Memory Ownership

## 1. Purpose

This document describes how LogForge creates, represents, and destroys one dynamically allocated log-processing task. It defines the memory ownership contract needed before tasks can safely be transferred between a producer, a queue, and worker threads.

## 2. Data structures

The current design uses:

```c
typedef struct {
    const char *timestamp;
    log_level_t level;
    const char *service;
    const char *message;
} log_record_t;

typedef struct {
    char *buffer;
    log_record_t record;
    bool parsed;
} log_task_t;
```

`log_task_t` owns `buffer`. The string members of `record` are non-owning pointers into that buffer. They must not be freed individually.

## 3. Creation and allocations

`create_raw_log_task_with_status(const char *input, log_task_t **task_out)`
performs the allocation and copy steps without parsing:

1. Reject invalid arguments or an occupied output pointer.
2. Compute the input length with `strlen()`.
3. Check that `sizeof(log_task_t) + input_length + 1` cannot overflow `size_t`.
4. Allocate one contiguous block large enough for `log_task_t` followed by
   `input_length + 1` bytes of input storage.
5. Point `task->buffer` immediately after the task structure.
6. Copy the input, including its terminating null byte, using `memcpy()`.
7. Initialize the record to zero and `parsed` to false.

`parse_log_task_with_status(task)` parses the task-owned buffer in place. On
success, the record pointers refer into the task buffer and `parsed` becomes
true. Repeated calls on an already parsed task return success without parsing
the mutated buffer a second time. A parse failure leaves ownership with the
caller; the caller remains responsible for destroying the task.

`create_log_task_with_status()` composes raw task creation and parsing, so the
existing reader and callers continue to receive already-parsed tasks. The task
metadata and copied input now use one dynamic allocation; the parser itself
performs no allocation. The input must be a valid null-terminated C string,
and task creation does not mutate the caller's input.

## 4. Ownership after creation

When `create_log_task()` succeeds, ownership of the returned task belongs to its caller. The caller is responsible for eventually calling `destroy_log_task()` or transferring ownership through a documented API.

When creation fails, the function returns `NULL` and releases any allocations it made before failing.

## 5. Destruction

`destroy_log_task()` accepts `NULL`. For a non-null task it calls `free(task)` once.
The input buffer is a trailing region within that same allocation, so freeing the
base task pointer releases both the task metadata and its input copy. The fields
`record.timestamp`, `record.service`, and `record.message` must not be passed to
`free()` because they point into the buffer region rather than to independent
allocations.

## 6. Object lifetime

The task and its trailing buffer remain valid until `destroy_log_task()` is called.
After successful parsing, the record string pointers also remain valid until
destruction. Before parsing, callers must not treat the zero-initialized record
as a valid log record. After destruction, the task pointer and every pointer
into its buffer are invalid and must not be used.

The caller must not destroy a task while another part of the program is reading it.

## 7. Producer-queue-worker ownership transfer

The queue and worker-pool lifecycle is:

```text
Producer creates parsed or raw task
        |
        v
Producer owns task
        |
        | successful queue insertion
        v
Queue owns task
        |
        | worker removes task
        v
Worker owns task
        |
        | parse (when using raw-task processing), callback, statistics
        v
Worker destroys task
```

A successful queue insertion transfers ownership. If insertion fails, the
producer retains ownership and must destroy the task or retry. A worker becomes
responsible for destruction only after it has successfully retrieved the task.
The processor retains parsed-task sequential and parallel APIs and also
provides `log_processor_run_parallel_batched_parsing()`, which queues raw tasks
and parses each task after a worker takes ownership of it.

## 8. Concurrency considerations

Independent task buffers allow a producer to create a new task without overwriting the contents of an earlier task. A task must nevertheless have a single clear owner during its lifecycle. No thread may read a task after it has been destroyed, and the producer must not modify a task after transferring it to the queue.

The task functions have no shared mutable global state. The worker-side parsing
path gives one worker exclusive ownership of each raw task while parsing it;
queue, worker-pool, and processor concurrency are covered by the normal and
ThreadSanitizer test suites.

## 9. Error handling

`create_log_task()` returns `NULL` for a null input, allocation failure, or
parse failure. Task creation performs one combined allocation; if that
allocation fails, no task is returned. If parsing fails after allocation,
`create_log_task_with_status()` destroys the whole task block before returning.

## 10. Current limitations

- The input is a null-terminated string; this API does not accept an explicit input length.
- The trailing task buffer is sized to the input string; the reader does not impose a maximum-record policy.
- Raw task construction and deferred parsing are integrated into the separate worker-side parsing processor API; the existing parsed-task APIs remain available.
- Queue ownership, cancellation, and shutdown behaviour are defined by the queue and worker-pool designs.


## 11. Standalone reusable task pool (M8.5.8.5)

`log_task_pool_t` is a separate allocation strategy under development. It owns
a fixed array of task slots and retains each slot's dynamically sized input
buffer across uses. A pooled task is embedded in the pool and therefore must
be returned with `log_task_pool_release_batch()`; it must not be passed to
`destroy_log_task()`. The pool is currently standalone and is not used by the
reader, worker pool, or processor. See [the task pool design](task_pool.md) for
its separate ownership lifecycle and synchronization rules.
