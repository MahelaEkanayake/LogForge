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
} log_task_t;
```

`log_task_t` owns `buffer`. The string members of `record` are non-owning pointers into that buffer. They must not be freed individually.

## 3. Creation and allocations

`create_log_task(const char *input)` performs these steps:

1. Reject a null input pointer.
2. Allocate one `log_task_t` object.
3. Compute the input length with `strlen()`.
4. Allocate `input_length + 1` bytes for the task buffer.
5. Copy the input, including its terminating null byte, using `memcpy()`.
6. Parse the owned buffer into `task->record`.
7. Return the task pointer on success.

There are two independent dynamic allocations on the successful path: the task structure and its input buffer. The parser itself performs no dynamic allocation.

The input must be a valid null-terminated C string. `create_log_task()` does not mutate the caller's original input.

## 4. Ownership after creation

When `create_log_task()` succeeds, ownership of the returned task belongs to its caller. The caller is responsible for eventually calling `destroy_log_task()` or transferring ownership through a documented API.

When creation fails, the function returns `NULL` and releases any allocations it made before failing.

## 5. Destruction

`destroy_log_task()` accepts `NULL`. For a non-null task it frees:

1. `task->buffer`;
2. `task` itself.

The buffer is freed first because the task structure contains the pointer to it. The fields `record.timestamp`, `record.service`, and `record.message` must not be passed to `free()` because they point into the buffer allocation rather than to independent allocations.

## 6. Object lifetime

The task, its buffer, and all record string pointers remain valid until `destroy_log_task()` is called. After destruction, the task pointer and every pointer into its buffer are invalid and must not be used.

The caller must not destroy a task while another part of the program is reading it.

## 7. Planned producer-queue-worker ownership transfer

The intended future lifecycle is:

```text
Producer creates task
        |
        v
Producer owns task
        |
        | successful queue insertion (future API contract)
        v
Queue owns task
        |
        | worker removes task
        v
Worker owns task
        |
        | processing completes
        v
Worker destroys task
```

This transfer is a design target, not current implemented behaviour: the production task queue and worker pool have not yet been integrated. The queue API must define whether a successful push transfers ownership. If insertion fails, the producer must retain ownership and destroy the task or retry according to the caller's policy. A worker becomes responsible for destruction only after it has successfully retrieved ownership of the task.

## 8. Concurrency considerations

Independent task buffers allow a producer to create a new task without overwriting the contents of an earlier task. A task must nevertheless have a single clear owner during its lifecycle. No thread may read a task after it has been destroyed, and the producer must not modify a task after transferring it to the queue.

The current task functions have no shared mutable global state, but full concurrent behaviour will be verified when queue and thread-pool integration is implemented.

## 9. Error handling

`create_log_task()` returns `NULL` for a null input, allocation failure, or parse failure. On any failure after the task structure has been allocated, cleanup must release all allocations already acquired.

## 10. Current limitations

- The input is a null-terminated string; this API does not accept an explicit input length.
- The task buffer is sized to the input string; file reading and maximum-record policies are not implemented yet.
- Task queue insertion, worker ownership, cancellation, and shutdown behaviour are not implemented yet.
