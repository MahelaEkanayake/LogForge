# ADR-004: Mutex- and Condition-Variable-Based Bounded Task Queue

- **Status:** Accepted
- **Milestone:** M3.3–M3.4

## Context

The sequential circular-buffer queue established FIFO storage and explicit task ownership, but it could not safely be shared between producer and consumer threads. A mutex was needed to protect queue metadata and slots. A retry loop based on `sched_yield()` was then useful for early concurrency experiments, but it wastes scheduling effort when the queue remains full or empty.

The queue also needs a shutdown mechanism so blocked producers and consumers can terminate without waiting forever.

## Decision

Use one `pthread_mutex_t` to protect the queue's buffer, indices, count, and closed state. Add two condition variables:

- `not_empty` for consumers waiting for work;
- `not_full` for producers waiting for capacity.

Expose both nonblocking `try_push`/`try_pop` operations and blocking `push`/`pop` operations. Condition waits use predicate-checking `while` loops. Successful insertions signal `not_empty`; successful removals signal `not_full`.

Add an idempotent `task_queue_close()` operation. Closing sets a permanent flag and broadcasts to both condition variables. Producers that observe closure fail without transferring task ownership. Consumers can drain tasks already queued and receive `TASK_QUEUE_CLOSED` only when the queue is closed and empty.

Require all producer and consumer threads to terminate before `task_queue_destroy()` is called.

## Consequences

### Positive

- Queue metadata and task-pointer slots are protected from concurrent modification.
- Producers and consumers block instead of repeatedly polling when no progress is possible.
- Shutdown wakes both producer and consumer waiters.
- Existing nonblocking operations remain available for callers that need immediate status results.
- Ownership transfer remains explicit and testable.

### Trade-offs and constraints

- A single mutex serializes queue metadata operations.
- No fairness guarantee is provided for waiting threads.
- The queue cannot be reopened after closure.
- Destroying the queue while any thread may access it or wait on its condition variables is unsupported; the application must close, join, and then destroy.
- Application-level producer/worker integration remains a separate milestone.
