# Reusable Task Pool Design — M8.5.8.5

## 1. Purpose and scope

The reusable task pool provides a bounded collection of task objects whose
input buffers are retained between uses. It is a standalone component at this
milestone. The worker pool and log processor do not yet acquire or release
pooled tasks; their existing `destroy_log_task()` lifecycle remains unchanged.

The initial goal is to validate pool mechanics and ownership independently
before integrating a recycle callback into worker shutdown and task dispatch.

## 2. Slot representation

The pool allocates one array of private slots and one free-index stack at
creation time. Each slot contains:

- an embedded `log_task_t` as its first member;
- a separately allocated input buffer, initially `NULL`;
- the buffer's retained capacity;
- an `in_use` ownership flag.

The task's `buffer` member points to the slot-owned buffer. The task record's
string fields point into that buffer after parsing. Unlike ordinary tasks
created by `create_raw_log_task_with_status()`, pooled tasks are not one
contiguous task-plus-buffer allocation. They are embedded task objects whose
buffer storage is separately retained by the pool.

## 3. Ownership lifecycle

A slot follows this state transition:

```text
FREE --acquire_batch--> CALLER_OWNED
CALLER_OWNED --release_batch--> FREE
```

`log_task_pool_acquire_batch()` returns exclusive ownership of one or more
slots to its caller. The caller may fill the input with
`log_task_pool_set_input()`, parse the task, and use the resulting record. It
must not share or release a task while another thread is accessing it.

`log_task_pool_release_batch()` validates the entire batch before changing
any slot. Tasks must be distinct, currently acquired, and members of the same
pool. On success, parsed record pointers are cleared, `parsed` is reset, and
the slots return to the free-index stack. Buffers are retained.

Pooled tasks must be returned with `log_task_pool_release_batch()`; they must
never be passed to `destroy_log_task()`, because their task structures are
embedded in the pool's slot array.

## 4. Batch acquisition and blocking

The pool has a mutex protecting the free-index stack, slot ownership flags,
and the outstanding count. A condition variable allows acquisition to block
when no slots are free.

Acquisition waits only until at least one slot is available. It then returns
immediately with up to `max_count` currently free slots. It does not wait to
fill the requested batch. This avoids batch-fill latency and is consistent
with the queue's partial-progress batch operations.

Batch release validates all task identities before changing ownership. It
broadcasts to waiters while still holding the pool mutex, then commits all slot
state changes before unlocking. A broadcast error therefore returns before any
slot is made free; an unlock error after commit is treated as a fatal
synchronization failure rather than returning an ambiguous ownership result.
This all-or-nothing result contract allows a worker-pool release callback to
retry a failed batch safely.

## 5. Buffer preparation and reuse

`log_task_pool_set_input()` copies a NUL-terminated input line into the
acquired task's buffer. It calls `realloc()` only when the new line requires
more capacity. Shorter or equally sized future lines reuse the retained buffer
without another allocator call.

Buffer growth occurs outside the pool mutex. This is safe under the API's
exclusive-owner rule: while a slot is acquired, no other valid caller may
prepare or release that task. Pool destruction is prohibited while any task is
outstanding. The input string must not alias the task's current buffer.

A failed `realloc()` leaves the slot's previous buffer allocation and contents
intact. The caller retains the task and can release it or retry preparation.

## 6. Capacity and backpressure

Pool capacity is fixed at creation. If all slots are acquired, the next batch
acquisition blocks until a caller releases at least one task. The pool does not
grow its slot array dynamically. Individual input buffers may grow to support
long records, and their high-water capacities remain retained until pool
destruction.

The pool does not impose a maximum input-line size. A workload containing one
exceptionally long line can increase the retained memory for the slot that
processed it.

## 7. Destruction

`log_task_pool_destroy()` returns `LOG_TASK_POOL_BUSY` without changing the
pool when outstanding tasks exist. Once all slots are free, destruction frees
all retained buffers, the free-index stack, the slot array, and synchronization
objects.

The caller must additionally ensure that no other thread is currently entering
or executing a pool API when destruction begins. As with the queue and worker
pool, concurrent object destruction is not supported.

## 8. Complexity and performance expectations

Pool creation allocates the slot array and free-index stack. Each slot's input
buffer is allocated lazily and grows only when a longer input is assigned.
Acquisition and release perform O(batch size) slot operations plus membership
validation during release. Membership lookup is currently linear in pool
capacity, which is acceptable for the small bounded capacities used in the
initial design but must be measured before larger capacities are adopted.

At the standalone M8.5.8.5 stage, no end-to-end performance improvement was
claimed. M8.5.8.7 subsequently integrated the pool through a separate
worker-parsed processor API while preserving the existing processor entry
points. Throughput and allocation behaviour still require a dedicated
benchmark comparison; correctness tests do not establish a speedup.


## Processor integration

The reusable task pool is integrated with the worker-parsed processor through
`log_processor_run_parallel_batched_parsing_with_task_pool()`. The producer
uses the reader's borrowed-line API and copies each line into a reusable slot.
Workers parse/process tasks and return completed batches through the custom
worker-pool release callback. See
[task_pool_processor.md](task_pool_processor.md).
