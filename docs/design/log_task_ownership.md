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

`create_raw_log_task_with_status(const char *input, log_task_t **task_out)`
performs the allocation and copy steps without parsing:

1. Reject invalid arguments or an occupied output pointer.
2. Allocate one `log_task_t` object.
3. Compute the input length with `strlen()`.
4. Allocate `input_length + 1` bytes for the task buffer.
5. Copy the input, including its terminating null byte, using `memcpy()`.
6. Initialize the record to zero and `parsed` to false.

`parse_log_task_with_status(task)` parses the task-owned buffer in place. On
success, the record pointers refer into the task buffer and `parsed` becomes
true. Repeated calls on an already parsed task return success without parsing
the mutated buffer a second time. A parse failure leaves ownership with the
caller; the caller remains responsible for destroying the task.

`create_log_task_with_status()` composes raw task creation and parsing, so the
existing reader and callers continue to receive already-parsed tasks. There
are still two independent dynamic allocations on successful task creation;
the parser itself performs no allocation. The input must be a valid
null-terminated C string, and task creation does not mutate the caller's input.

## 4. Ownership after creation

When `create_log_task()` succeeds, ownership of the returned task belongs to its caller. The caller is responsible for eventually calling `destroy_log_task()` or transferring ownership through a documented API.

When creation fails, the function returns `NULL` and releases any allocations it made before failing.

## 5. Destruction

`destroy_log_task()` accepts `NULL`. For a non-null task it frees:

1. `task->buffer`;
2. `task` itself.

The buffer is freed first because the task structure contains the pointer to it. The fields `record.timestamp`, `record.service`, and `record.message` must not be passed to `free()` because they point into the buffer allocation rather than to independent allocations.

## 6. Object lifetime

The task and its buffer remain valid until `destroy_log_task()` is called. After successful parsing, the record string pointers also remain valid until destruction. Before parsing, callers must not treat the zero-initialized record as a valid log record. After destruction, the task pointer and every pointer into its buffer are invalid and must not be used.

The caller must not destroy a task while another part of the program is reading it.

## 7. Producer-queue-worker ownership transfer

The current queue and worker-pool lifecycle is:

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
The current processor still uses parsed tasks; worker-side raw parsing is a
subsequent integration step.

## 8. Concurrency considerations

Independent task buffers allow a producer to create a new task without overwriting the contents of an earlier task. A task must nevertheless have a single clear owner during its lifecycle. No thread may read a task after it has been destroyed, and the producer must not modify a task after transferring it to the queue.

The current task functions have no shared mutable global state, but full concurrent behaviour will be verified when queue and thread-pool integration is implemented.

## 9. Error handling

`create_log_task()` returns `NULL` for a null input, allocation failure, or parse failure. On any failure after the task structure has been allocated, cleanup must release all allocations already acquired.

## 10. Current limitations

- The input is a null-terminated string; this API does not accept an explicit input length.
- The task buffer is sized to the input string; the reader does not impose a maximum-record policy.
- Raw task construction and deferred parsing are available as primitives. The processor has not yet been changed to parse raw tasks on worker threads.
- Queue ownership, cancellation, and shutdown behaviour are defined by the queue and worker-pool designs.
